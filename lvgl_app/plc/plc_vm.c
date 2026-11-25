#include "plc.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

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

static uint8_t read_bit(const PlcMemory *memory, const PlcBitRef *ref)
{
    switch (ref->device) {
    case PLC_DEV_X:
        return ref->address < PLC_X_COUNT ? memory->x[ref->address] : 0u;
    case PLC_DEV_Y:
        return ref->address < PLC_Y_COUNT ? memory->y[ref->address] : 0u;
    case PLC_DEV_M:
        return ref->address < PLC_M_COUNT ? memory->m[ref->address] : 0u;
    case PLC_DEV_T:
        return ref->address < PLC_T_COUNT ? memory->t[ref->address] : 0u;
    default:
        return 0u;
    }
}

static void write_bit(PlcMemory *memory, const PlcBitRef *ref, uint8_t value)
{
    uint8_t normalized = value != 0u ? 1u : 0u;

    switch (ref->device) {
    case PLC_DEV_Y:
        if (ref->address < PLC_Y_COUNT) {
            memory->y[ref->address] = normalized;
        }
        break;
    case PLC_DEV_M:
        if (ref->address < PLC_M_COUNT) {
            memory->m[ref->address] = normalized;
        }
        break;
    case PLC_DEV_X:
    default:
        break;
    }
}

void plc_memory_init(PlcMemory *memory)
{
    if (memory != NULL) {
        memset(memory, 0, sizeof(*memory));
    }
}

uint8_t plc_memory_get_bit(const PlcMemory *memory, PlcDevice device,
                           uint16_t address)
{
    if (memory == NULL || address >= device_limit(device)) {
        return 0u;
    }
    switch (device) {
    case PLC_DEV_X:
        return memory->x[address];
    case PLC_DEV_Y:
        return memory->y[address];
    case PLC_DEV_M:
        return memory->m[address];
    case PLC_DEV_T:
        return memory->t[address];
    default:
        return 0u;
    }
}

void plc_memory_set_bit(PlcMemory *memory, PlcDevice device, uint16_t address,
                        uint8_t value)
{
    uint8_t normalized = value != 0u ? 1u : 0u;

    if (memory == NULL || address >= device_limit(device)) {
        return;
    }
    switch (device) {
    case PLC_DEV_X:
        memory->x[address] = normalized;
        break;
    case PLC_DEV_Y:
        memory->y[address] = normalized;
        break;
    case PLC_DEV_M:
        memory->m[address] = normalized;
        break;
    case PLC_DEV_T:
        memory->t[address] = normalized;
        break;
    default:
        break;
    }
}

void plc_runtime_init(PlcRuntime *runtime)
{
    if (runtime != NULL) {
        memset(runtime, 0, sizeof(*runtime));
        /* M8002/M8003 are driven from first_scan, so the very first scan must
         * report first_scan == 1 before plc_scan clears it. */
        runtime->first_scan = 1u;
    }
}

static PlcStatus require_acc(const PlcRuntime *runtime, const PlcInstruction *in,
                             PlcDiagnostic *diag)
{
    if (!runtime->has_acc) {
        set_diag(diag, PLC_ERR_LOGIC, in->line,
                 "instruction requires a preceding LD/LDI");
        return PLC_ERR_LOGIC;
    }
    if (runtime->rung_done) {
        set_diag(diag, PLC_ERR_LOGIC, in->line,
                 "instruction follows an output coil; start a new rung with LD");
        return PLC_ERR_LOGIC;
    }
    return PLC_OK;
}

static PlcStatus push_block(PlcRuntime *runtime, uint8_t value,
                            const PlcInstruction *in, PlcDiagnostic *diag)
{
    if (runtime->block_sp >= PLC_STACK_DEPTH) {
        set_diag(diag, PLC_ERR_STACK, in->line,
                 "logic block stack overflow");
        return PLC_ERR_STACK;
    }
    runtime->block_stack[runtime->block_sp++] = value;
    return PLC_OK;
}

static PlcStatus push_mps(PlcRuntime *runtime, uint8_t value,
                          const PlcInstruction *in, PlcDiagnostic *diag)
{
    if (runtime->mps_sp >= PLC_STACK_DEPTH) {
        set_diag(diag, PLC_ERR_STACK, in->line, "MPS stack overflow");
        return PLC_ERR_STACK;
    }
    runtime->mps_stack[runtime->mps_sp++] = value;
    return PLC_OK;
}

PlcStatus plc_scan(const PlcProgram *program, PlcMemory *memory,
                   PlcRuntime *runtime, uint64_t now_ms, PlcDiagnostic *diag)
{
    uint16_t i;
    uint64_t elapsed_ms = 0u;

    if (program == NULL || memory == NULL || runtime == NULL) {
        set_diag(diag, PLC_ERR_ARGUMENT, 0, "program, memory or runtime is null");
        return PLC_ERR_ARGUMENT;
    }

    if (!runtime->started) {
        runtime->started = 1u;
        runtime->start_ms = now_ms;
    } else if (now_ms < runtime->start_ms) {
        runtime->start_ms = now_ms;
    }
    elapsed_ms = now_ms - runtime->start_ms;

    /* System relays are recomputed at the beginning of every scan. */
    memory->m[8000] = 1u;                               /* always ON */
    memory->m[8001] = 0u;                               /* M8000 inverse */
    memory->m[8002] = runtime->first_scan != 0u ? 1u : 0u;
    memory->m[8003] = runtime->first_scan != 0u ? 0u : 1u;
    memory->m[8013] = ((elapsed_ms / 500u) & 1u) != 0u ? 1u : 0u;
    runtime->first_scan = 0u;

    runtime->acc = 0u;
    runtime->has_acc = 0u;
    runtime->rung_done = 0u;
    runtime->block_sp = 0u;
    runtime->mps_sp = 0u;

    for (i = 0; i < program->count; ++i) {
        const PlcInstruction *in = &program->code[i];
        uint8_t bit;
        PlcStatus status;

        if (in->op == PLC_OP_END) {
            break;
        }

        switch (in->op) {
        case PLC_OP_LD:
        case PLC_OP_LDI:
            if (runtime->rung_done) {
                if (runtime->block_sp != 0u || runtime->mps_sp != 0u) {
                    set_diag(diag, PLC_ERR_STACK, in->line,
                             "new rung starts before branch stack is closed");
                    return PLC_ERR_STACK;
                }
            } else if (runtime->has_acc) {
                status = push_block(runtime, runtime->acc, in, diag);
                if (status != PLC_OK) {
                    return status;
                }
            }
            bit = read_bit(memory, &in->ref);
            if (in->op == PLC_OP_LDI) {
                bit = bit != 0u ? 0u : 1u;
            }
            runtime->acc = bit;
            runtime->has_acc = 1u;
            runtime->rung_done = 0u;
            break;

        case PLC_OP_AND:
        case PLC_OP_ANI:
        case PLC_OP_OR:
        case PLC_OP_ORI:
            status = require_acc(runtime, in, diag);
            if (status != PLC_OK) {
                return status;
            }
            bit = read_bit(memory, &in->ref);
            if (in->op == PLC_OP_ANI || in->op == PLC_OP_ORI) {
                bit = bit != 0u ? 0u : 1u;
            }
            if (in->op == PLC_OP_AND || in->op == PLC_OP_ANI) {
                runtime->acc = (runtime->acc != 0u && bit != 0u) ? 1u : 0u;
            } else {
                runtime->acc = (runtime->acc != 0u || bit != 0u) ? 1u : 0u;
            }
            break;

        case PLC_OP_ANB:
        case PLC_OP_ORB:
            status = require_acc(runtime, in, diag);
            if (status != PLC_OK) {
                return status;
            }
            if (runtime->block_sp == 0u) {
                set_diag(diag, PLC_ERR_STACK, in->line,
                         "no preceding logic block to combine");
                return PLC_ERR_STACK;
            }
            bit = runtime->block_stack[runtime->block_sp - 1u];
            runtime->block_sp--;
            if (in->op == PLC_OP_ANB) {
                runtime->acc = (runtime->acc != 0u && bit != 0u) ? 1u : 0u;
            } else {
                runtime->acc = (runtime->acc != 0u || bit != 0u) ? 1u : 0u;
            }
            break;

        case PLC_OP_OUT:
        case PLC_OP_SET:
        case PLC_OP_RST:
            if (!runtime->has_acc) {
                set_diag(diag, PLC_ERR_LOGIC, in->line,
                         "output instruction requires a preceding LD/LDI");
                return PLC_ERR_LOGIC;
            }
            if (runtime->block_sp != 0u) {
                set_diag(diag, PLC_ERR_STACK, in->line,
                         "output instruction has an unclosed logic block");
                return PLC_ERR_STACK;
            }
            if (in->op == PLC_OP_OUT) {
                write_bit(memory, &in->ref, runtime->acc);
            } else if (in->op == PLC_OP_SET) {
                if (runtime->acc != 0u) {
                    write_bit(memory, &in->ref, 1u);
                }
            } else {
                if (runtime->acc != 0u) {
                    write_bit(memory, &in->ref, 0u);
                }
            }
            runtime->rung_done = 1u;
            break;

        case PLC_OP_TON: {
            PlcTimerState *timer;
            uint32_t elapsed_ms;

            status = require_acc(runtime, in, diag);
            if (status != PLC_OK) {
                return status;
            }
            if (runtime->block_sp != 0u) {
                set_diag(diag, PLC_ERR_STACK, in->line,
                         "timer instruction has an unclosed logic block");
                return PLC_ERR_STACK;
            }
            if (in->ref.device != PLC_DEV_T) {
                set_diag(diag, PLC_ERR_OPERAND, in->line,
                         "TON requires a T timer device");
                return PLC_ERR_OPERAND;
            }

            timer = &runtime->timers[in->ref.address];
            timer->preset_ms = in->operand;

            if (runtime->acc != 0u) {
                if (!timer->started) {
                    timer->started = 1u;
                    timer->last_ms = now_ms;
                    timer->accumulated_ms = 0u;
                    timer->done = 0u;
                }
                if (now_ms >= timer->last_ms) {
                    elapsed_ms = (uint32_t)(now_ms - timer->last_ms);
                } else {
                    elapsed_ms = 0u; /* monotonic clock must not go back */
                }
                timer->last_ms = now_ms;
                timer->accumulated_ms += elapsed_ms;
                if (timer->accumulated_ms >= timer->preset_ms) {
                    timer->accumulated_ms = timer->preset_ms;
                    timer->done = 1u;
                } else {
                    timer->done = 0u;
                }
                memory->t[in->ref.address] = timer->done ? 1u : 0u;
            } else {
                timer->started = 0u;
                timer->accumulated_ms = 0u;
                timer->done = 0u;
                timer->last_ms = now_ms;
                memory->t[in->ref.address] = 0u;
            }
            runtime->rung_done = 1u;
            break;
        }

        case PLC_OP_MPS:
            status = require_acc(runtime, in, diag);
            if (status != PLC_OK) {
                return status;
            }
            status = push_mps(runtime, runtime->acc, in, diag);
            if (status != PLC_OK) {
                return status;
            }
            break;

        case PLC_OP_MRD:
            if (!runtime->has_acc) {
                set_diag(diag, PLC_ERR_LOGIC, in->line,
                         "MRD requires a preceding LD/LDI");
                return PLC_ERR_LOGIC;
            }
            if (runtime->mps_sp == 0u) {
                set_diag(diag, PLC_ERR_STACK, in->line,
                         "MRD without a preceding MPS");
                return PLC_ERR_STACK;
            }
            runtime->acc = runtime->mps_stack[runtime->mps_sp - 1u];
            runtime->rung_done = 0u;
            break;

        case PLC_OP_MPP:
            if (!runtime->has_acc) {
                set_diag(diag, PLC_ERR_LOGIC, in->line,
                         "MPP requires a preceding LD/LDI");
                return PLC_ERR_LOGIC;
            }
            if (runtime->mps_sp == 0u) {
                set_diag(diag, PLC_ERR_STACK, in->line,
                         "MPP without a preceding MPS");
                return PLC_ERR_STACK;
            }
            runtime->mps_sp--;
            runtime->acc = runtime->mps_stack[runtime->mps_sp];
            runtime->rung_done = 0u;
            break;

        case PLC_OP_NOP:
            break;

        default:
            set_diag(diag, PLC_ERR_UNSUPPORTED, in->line,
                     "unsupported opcode %d", (int)in->op);
            return PLC_ERR_UNSUPPORTED;
        }
    }

    if (runtime->block_sp != 0u) {
        set_diag(diag, PLC_ERR_STACK, 0, "unclosed ANB/ORB logic block");
        return PLC_ERR_STACK;
    }
    if (runtime->mps_sp != 0u) {
        set_diag(diag, PLC_ERR_STACK, 0, "missing MPP for MPS");
        return PLC_ERR_STACK;
    }

    return PLC_OK;
}

uint32_t plc_timer_get_preset_ms(const PlcRuntime *runtime, uint16_t address)
{
    if (runtime == NULL || address >= PLC_T_COUNT) {
        return 0u;
    }
    return runtime->timers[address].preset_ms;
}

uint32_t plc_timer_get_et_ms(const PlcRuntime *runtime, uint16_t address)
{
    if (runtime == NULL || address >= PLC_T_COUNT) {
        return 0u;
    }
    return runtime->timers[address].accumulated_ms;
}
