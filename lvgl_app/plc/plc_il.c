#include "plc.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define PLC_LINE_MAX 512u

static void set_diag(PlcDiagnostic *diag, PlcStatus status, uint32_t line,
                     const char *fmt, ...)
{
    va_list args;

    if (diag == NULL) {
        return;
    }

    diag->status = status;
    diag->line = line;
    va_start(args, fmt);
    (void)vsnprintf(diag->message, sizeof(diag->message), fmt, args);
    va_end(args);
}

const char *plc_status_text(PlcStatus status)
{
    switch (status) {
    case PLC_OK:
        return "ok";
    case PLC_ERR_ARGUMENT:
        return "invalid argument";
    case PLC_ERR_SYNTAX:
        return "syntax error";
    case PLC_ERR_OPERAND:
        return "invalid operand";
    case PLC_ERR_ADDRESS:
        return "invalid device address";
    case PLC_ERR_UNSUPPORTED:
        return "unsupported instruction";
    case PLC_ERR_PROGRAM_FULL:
        return "program is full";
    case PLC_ERR_DUPLICATE_COIL:
        return "duplicate output coil";
    case PLC_ERR_STACK:
        return "logic stack error";
    case PLC_ERR_LOGIC:
        return "logic sequence error";
    default:
        return "unknown error";
    }
}

static int equal_ascii_nocase(const char *left, const char *right)
{
    while (*left != '\0' && *right != '\0') {
        unsigned char a = (unsigned char)*left;
        unsigned char b = (unsigned char)*right;

        if (toupper(a) != toupper(b)) {
            return 0;
        }
        ++left;
        ++right;
    }
    return *left == '\0' && *right == '\0';
}

static char *trim(char *text)
{
    char *end;

    while (*text != '\0' && isspace((unsigned char)*text)) {
        ++text;
    }
    end = text + strlen(text);
    while (end > text && isspace((unsigned char)end[-1])) {
        --end;
    }
    *end = '\0';
    return text;
}

static uint16_t device_limit(PlcDevice device)
{
    switch (device) {
    case PLC_DEV_X:
        return PLC_X_COUNT;
    case PLC_DEV_Y:
        return PLC_Y_COUNT;
    case PLC_DEV_M:
        return PLC_M_COUNT;
    case PLC_DEV_T:
        return PLC_T_COUNT;
    default:
        return 0;
    }
}

static PlcStatus parse_bit_ref(const char *text, PlcBitRef *ref,
                               PlcDiagnostic *diag, uint32_t line)
{
    const char *cursor = text;
    PlcDevice device;
    unsigned base;
    unsigned value = 0;
    unsigned digits = 0;

    if (cursor == NULL || *cursor == '\0') {
        set_diag(diag, PLC_ERR_OPERAND, line, "missing bit device");
        return PLC_ERR_OPERAND;
    }

    switch (toupper((unsigned char)*cursor)) {
    case 'X':
        device = PLC_DEV_X;
        base = 8u;
        break;
    case 'Y':
        device = PLC_DEV_Y;
        base = 8u;
        break;
    case 'M':
        device = PLC_DEV_M;
        base = 10u;
        break;
    case 'T':
        device = PLC_DEV_T;
        base = 10u;
        break;
    case 'D':
    case 'C':
        set_diag(diag, PLC_ERR_UNSUPPORTED, line,
                 "device '%c' is not part of the relay core", *cursor);
        return PLC_ERR_UNSUPPORTED;
    default:
        set_diag(diag, PLC_ERR_OPERAND, line,
                 "expected X/Y/M bit device, got '%s'", text);
        return PLC_ERR_OPERAND;
    }
    ++cursor;

    while (*cursor != '\0') {
        unsigned digit;

        if (!isdigit((unsigned char)*cursor)) {
            set_diag(diag, PLC_ERR_ADDRESS, line,
                     "invalid character in device address '%s'", text);
            return PLC_ERR_ADDRESS;
        }
        digit = (unsigned)(*cursor - '0');
        if (digit >= base) {
            set_diag(diag, PLC_ERR_ADDRESS, line,
                     "device address '%s' is not valid base-%u", text, base);
            return PLC_ERR_ADDRESS;
        }
        if (value > (65535u - digit) / base) {
            set_diag(diag, PLC_ERR_ADDRESS, line,
                     "device address '%s' is too large", text);
            return PLC_ERR_ADDRESS;
        }
        value = value * base + digit;
        ++digits;
        ++cursor;
    }

    if (digits == 0u) {
        set_diag(diag, PLC_ERR_ADDRESS, line,
                 "device address '%s' has no number", text);
        return PLC_ERR_ADDRESS;
    }
    if (value >= device_limit(device)) {
        set_diag(diag, PLC_ERR_ADDRESS, line,
                 "device address '%s' is out of range", text);
        return PLC_ERR_ADDRESS;
    }

    ref->device = device;
    ref->address = (uint16_t)value;
    return PLC_OK;
}

typedef struct {
    const char *name;
    PlcOp op;
    bool takes_ref;
} OpDef;

static const OpDef kOps[] = {
    {"LD", PLC_OP_LD, true},   {"LDI", PLC_OP_LDI, true},
    {"AND", PLC_OP_AND, true}, {"ANI", PLC_OP_ANI, true},
    {"OR", PLC_OP_OR, true},   {"ORI", PLC_OP_ORI, true},
    {"ANB", PLC_OP_ANB, false}, {"ORB", PLC_OP_ORB, false},
    {"OUT", PLC_OP_OUT, true}, {"SET", PLC_OP_SET, true},
    {"RST", PLC_OP_RST, true}, {"TON", PLC_OP_TON, false},
    {"TMR", PLC_OP_TON, false}, {"MPS", PLC_OP_MPS, false},
    {"MRD", PLC_OP_MRD, false}, {"MPP", PLC_OP_MPP, false},
    {"NOP", PLC_OP_NOP, false}, {"END", PLC_OP_END, false},
    {"MAINEND", PLC_OP_END, false}
};

static PlcStatus append_instruction(PlcProgram *program, PlcOp op,
                                    const PlcBitRef *ref, uint32_t operand,
                                    uint32_t line, PlcDiagnostic *diag)
{
    PlcInstruction *instruction;

    if (program->count >= PLC_MAX_CODE) {
        set_diag(diag, PLC_ERR_PROGRAM_FULL, line,
                 "program exceeds %u instructions", (unsigned)PLC_MAX_CODE);
        return PLC_ERR_PROGRAM_FULL;
    }

    instruction = &program->code[program->count++];
    instruction->op = op;
    instruction->line = line;
    instruction->operand = operand;
    if (ref != NULL) {
        instruction->ref = *ref;
    } else {
        instruction->ref.device = PLC_DEV_X;
        instruction->ref.address = 0;
    }
    return PLC_OK;
}

static PlcStatus parse_time_operand(const char *text, uint32_t *value,
                                    PlcDiagnostic *diag, uint32_t line)
{
    const char *cursor = text;
    unsigned long parsed = 0u;

    if (*cursor == 'K' || *cursor == 'k') {
        ++cursor;
    }
    if (*cursor == '\0') {
        set_diag(diag, PLC_ERR_OPERAND, line,
                 "time value '%s' has no number", text);
        return PLC_ERR_OPERAND;
    }
    while (*cursor != '\0') {
        if (!isdigit((unsigned char)*cursor)) {
            set_diag(diag, PLC_ERR_OPERAND, line,
                     "invalid character in time value '%s'", text);
            return PLC_ERR_OPERAND;
        }
        parsed = parsed * 10u + (unsigned long)(*cursor - '0');
        if (parsed > 2147483647ul) {
            set_diag(diag, PLC_ERR_OPERAND, line,
                     "time value '%s' is too large", text);
            return PLC_ERR_OPERAND;
        }
        ++cursor;
    }
    *value = (uint32_t)parsed;
    return PLC_OK;
}

static PlcStatus parse_statement(char *text, uint32_t line, PlcProgram *program,
                                 PlcDiagnostic *diag)
{
    char *tokens[3];
    unsigned token_count = 0;
    char *cursor = text;
    const OpDef *definition = NULL;
    size_t i;
    PlcBitRef ref;
    PlcStatus status;

    while (*cursor != '\0') {
        if (token_count == 3u) {
            set_diag(diag, PLC_ERR_SYNTAX, line, "too many operands");
            return PLC_ERR_SYNTAX;
        }
        while (*cursor != '\0' && isspace((unsigned char)*cursor)) {
            ++cursor;
        }
        if (*cursor == '\0') {
            break;
        }
        tokens[token_count++] = cursor;
        while (*cursor != '\0' && !isspace((unsigned char)*cursor)) {
            ++cursor;
        }
        if (*cursor != '\0') {
            *cursor = '\0';
            ++cursor;
        }
    }

    if (token_count == 0u) {
        return PLC_OK;
    }

    for (i = 0; i < sizeof(kOps) / sizeof(kOps[0]); ++i) {
        if (equal_ascii_nocase(tokens[0], kOps[i].name)) {
            definition = &kOps[i];
            break;
        }
    }

    if (definition == NULL) {
        if (equal_ascii_nocase(tokens[0], "MOV") ||
            equal_ascii_nocase(tokens[0], "CRC") ||
            equal_ascii_nocase(tokens[0], "SERIALSR")) {
            set_diag(diag, PLC_ERR_UNSUPPORTED, line,
                     "instruction '%s' is not implemented in the relay core",
                     tokens[0]);
            return PLC_ERR_UNSUPPORTED;
        }
        set_diag(diag, PLC_ERR_UNSUPPORTED, line,
                 "unknown instruction '%s'", tokens[0]);
        return PLC_ERR_UNSUPPORTED;
    }

    if (definition->op == PLC_OP_TON) {
        uint32_t operand = 0u;

        if (token_count != 3u) {
            set_diag(diag, PLC_ERR_OPERAND, line,
                     "instruction '%s' requires a T address and a time value",
                     definition->name);
            return PLC_ERR_OPERAND;
        }
        status = parse_bit_ref(tokens[1], &ref, diag, line);
        if (status != PLC_OK) {
            return status;
        }
        if (ref.device != PLC_DEV_T) {
            set_diag(diag, PLC_ERR_OPERAND, line,
                     "instruction '%s' requires a T timer address",
                     definition->name);
            return PLC_ERR_OPERAND;
        }
        status = parse_time_operand(tokens[2], &operand, diag, line);
        if (status != PLC_OK) {
            return status;
        }
        return append_instruction(program, PLC_OP_TON, &ref, operand, line, diag);
    }

    if (definition->takes_ref) {
        if (token_count != 2u) {
            set_diag(diag, PLC_ERR_OPERAND, line,
                     "instruction '%s' requires one X/Y/M operand",
                     definition->name);
            return PLC_ERR_OPERAND;
        }
        status = parse_bit_ref(tokens[1], &ref, diag, line);
        if (status != PLC_OK) {
            return status;
        }
    } else {
        if (token_count != 1u) {
            set_diag(diag, PLC_ERR_OPERAND, line,
                     "instruction '%s' takes no operand", definition->name);
            return PLC_ERR_OPERAND;
        }
        ref.device = PLC_DEV_X;
        ref.address = 0;
    }

    return append_instruction(program, definition->op,
                              definition->takes_ref ? &ref : NULL, 0u, line,
                              diag);
}

void plc_program_init(PlcProgram *program)
{
    if (program != NULL) {
        memset(program, 0, sizeof(*program));
    }
}

static bool ref_is_valid(const PlcBitRef *ref)
{
    return ref->device >= PLC_DEV_X && ref->device <= PLC_DEV_T &&
           ref->address < device_limit(ref->device);
}

static bool ref_is_equal(const PlcBitRef *left, const PlcBitRef *right)
{
    return left->device == right->device && left->address == right->address;
}

PlcStatus plc_program_validate(const PlcProgram *program, PlcDiagnostic *diag)
{
    uint16_t i;

    if (program == NULL) {
        set_diag(diag, PLC_ERR_ARGUMENT, 0, "program is null");
        return PLC_ERR_ARGUMENT;
    }
    if (program->count > PLC_MAX_CODE) {
        set_diag(diag, PLC_ERR_PROGRAM_FULL, 0,
                 "program exceeds %u instructions", (unsigned)PLC_MAX_CODE);
        return PLC_ERR_PROGRAM_FULL;
    }

    for (i = 0; i < program->count; ++i) {
        const PlcInstruction *instruction = &program->code[i];
        bool needs_ref;

        switch (instruction->op) {
        case PLC_OP_LD:
        case PLC_OP_LDI:
        case PLC_OP_AND:
        case PLC_OP_ANI:
        case PLC_OP_OR:
        case PLC_OP_ORI:
        case PLC_OP_OUT:
        case PLC_OP_SET:
        case PLC_OP_RST:
        case PLC_OP_TON:
            needs_ref = true;
            break;
        case PLC_OP_ANB:
        case PLC_OP_ORB:
        case PLC_OP_MPS:
        case PLC_OP_MRD:
        case PLC_OP_MPP:
        case PLC_OP_NOP:
        case PLC_OP_END:
            needs_ref = false;
            break;
        default:
            set_diag(diag, PLC_ERR_UNSUPPORTED, instruction->line,
                     "unsupported opcode %d", (int)instruction->op);
            return PLC_ERR_UNSUPPORTED;
        }

        if (!needs_ref) {
            continue;
        }
        if (!ref_is_valid(&instruction->ref)) {
            set_diag(diag, PLC_ERR_ADDRESS, instruction->line,
                     "invalid bit device in instruction");
            return PLC_ERR_ADDRESS;
        }
        if ((instruction->op == PLC_OP_OUT ||
             instruction->op == PLC_OP_SET ||
             instruction->op == PLC_OP_RST) &&
            instruction->ref.device == PLC_DEV_X) {
            set_diag(diag, PLC_ERR_ADDRESS, instruction->line,
                     "X is an input device and cannot be written");
            return PLC_ERR_ADDRESS;
        }
        if (instruction->op == PLC_OP_TON &&
            instruction->ref.device != PLC_DEV_T) {
            set_diag(diag, PLC_ERR_OPERAND, instruction->line,
                     "TON requires a T timer device");
            return PLC_ERR_OPERAND;
        }
        if (instruction->op == PLC_OP_OUT) {
            uint16_t j;

            for (j = 0; j < i; ++j) {
                if (program->code[j].op == PLC_OP_OUT &&
                    ref_is_equal(&program->code[j].ref, &instruction->ref)) {
                    set_diag(diag, PLC_ERR_DUPLICATE_COIL,
                             instruction->line,
                             "output coil is written more than once");
                    return PLC_ERR_DUPLICATE_COIL;
                }
            }
        }
    }

    return PLC_OK;
}

PlcStatus plc_program_parse(PlcProgram *program, const char *source,
                            PlcDiagnostic *diag)
{
    const char *cursor;
    uint32_t line_number = 0;
    char line_buffer[PLC_LINE_MAX];

    if (program == NULL || source == NULL) {
        set_diag(diag, PLC_ERR_ARGUMENT, 0, "program or source is null");
        return PLC_ERR_ARGUMENT;
    }

    plc_program_init(program);
    if (diag != NULL) {
        diag->status = PLC_OK;
        diag->line = 0;
        diag->message[0] = '\0';
    }

    cursor = source;
    if (strncmp(cursor, "\xEF\xBB\xBF", 3u) == 0) {
        cursor += 3;
    }

    while (*cursor != '\0') {
        size_t length = 0;
        char *text;
        char *comment;
        PlcStatus status;

        ++line_number;
        while (*cursor != '\0' && *cursor != '\n') {
            if (length + 1u >= sizeof(line_buffer)) {
                set_diag(diag, PLC_ERR_SYNTAX, line_number,
                         "source line exceeds %u bytes",
                         (unsigned)sizeof(line_buffer));
                return PLC_ERR_SYNTAX;
            }
            line_buffer[length++] = *cursor++;
        }
        line_buffer[length] = '\0';
        if (*cursor == '\n') {
            ++cursor;
        }

        comment = strstr(line_buffer, "//");
        if (comment != NULL) {
            *comment = '\0';
        }
        text = trim(line_buffer);
        if (*text == '\0') {
            continue;
        }

        status = parse_statement(text, line_number, program, diag);
        if (status != PLC_OK) {
            return status;
        }

        if (program->count > 0u &&
            program->code[program->count - 1u].op == PLC_OP_END) {
            break;
        }
    }

    return plc_program_validate(program, diag);
}
