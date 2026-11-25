/*
 * Ladder -> relay IL compilation.
 *
 * Kept free of LVGL so the editor and the host tests compile the same way.
 * The relay VM implements the standard block semantics: LD/LDI starts a new
 * block (pushing the previous accumulator), ANB/ORB combine the top block with
 * the accumulator. That is exactly what nested series/parallel needs.
 *
 * A rung is a series chain of slots; a slot is a contact or a parallel block
 * whose two branches are again chains. Emission is therefore recursive:
 *
 *   chain  -> block(0) then AND/ANI for contacts, ANB for nested blocks
 *   block  -> chain(branch 0), chain(branch 1), ORB
 */
#include "plc_program.h"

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

static void format_address(PlcDevice device, uint16_t address, char *out,
                           size_t out_size)
{
    if (device == PLC_DEV_M) {
        (void)snprintf(out, out_size, "M%u", (unsigned)address);
    } else if (device == PLC_DEV_T) {
        (void)snprintf(out, out_size, "T%u", (unsigned)address);
    } else {
        (void)snprintf(out, out_size, "%c%o",
                       device == PLC_DEV_X ? 'X' : 'Y',
                       (unsigned)address);
    }
}

static int append_line(char *buffer, size_t capacity, size_t *used,
                       const char *fmt, ...)
{
    va_list args;
    int written;

    if (*used >= capacity) {
        return 0;
    }
    va_start(args, fmt);
    written = vsnprintf(buffer + *used, capacity - *used, fmt, args);
    va_end(args);
    if (written < 0 || (size_t)written >= capacity - *used) {
        return 0;
    }
    *used += (size_t)written;
    return 1;
}

/* Emit one logic block for a chain. Returns the number of slots emitted, or
 * -1 when the output buffer is full. */
static int emit_chain(const PlcRung *rung, const PlcSlot *slots, int count,
                      char *buffer, size_t capacity, size_t *used,
                      unsigned depth, PlcDiagnostic *diag)
{
    int index;
    int emitted = 0;

    if (depth > PLC_MODEL_BLOCKS) {
        set_diag(diag, PLC_ERR_STACK, 0, "ladder nesting is too deep");
        return -1;
    }

    for (index = 0; index < count; ++index) {
        const PlcSlot *slot = &slots[index];
        char address[16];

        if (slot->kind == PLC_SLOT_EMPTY) {
            continue;
        }
        if (slot->kind == PLC_SLOT_BLOCK) {
            const PlcBlock *block = &rung->blocks[slot->block];
            int branch_emitted = 0;
            size_t branch;

            for (branch = 0; branch < PLC_MODEL_BRANCHES; ++branch) {
                int result = emit_chain(rung, block->branches[branch],
                                        (int)PLC_MODEL_CONTACTS, buffer,
                                        capacity, used, depth + 1u, diag);

                if (result < 0) {
                    return -1;
                }
                if (result == 0) {
                    continue;
                }
                if (branch_emitted > 0 &&
                    !append_line(buffer, capacity, used, "ORB\n")) {
                    return -1;
                }
                ++branch_emitted;
            }

            if (branch_emitted == 0) {
                if (!append_line(buffer, capacity, used, "LD M8000\n")) {
                    return -1;
                }
            } else if (emitted == 0) {
                /* The block already sits in the accumulator; nothing to add. */
                ++emitted;
                continue;
            } else if (!append_line(buffer, capacity, used, "ANB\n")) {
                return -1;
            }
            ++emitted;
            continue;
        }

        format_address((PlcDevice)slot->device, slot->address, address,
                       sizeof(address));
        if (emitted == 0) {
            if (!append_line(buffer, capacity, used, "%s %s\n",
                             slot->type == PLC_CONTACT_NO ? "LD" : "LDI",
                             address)) {
                return -1;
            }
        } else if (!append_line(buffer, capacity, used, "%s %s\n",
                                slot->type == PLC_CONTACT_NO ? "AND" : "ANI",
                                address)) {
            return -1;
        }
        ++emitted;
    }
    return emitted;
}

PlcStatus plc_project_compile(const PlcProject *project, char *source,
                              size_t capacity, PlcDiagnostic *diag)
{
    size_t used = 0;
    size_t rung_index;
    int any_coil = 0;

    if (project == NULL || source == NULL || capacity == 0u) {
        set_diag(diag, PLC_ERR_ARGUMENT, 0, "project or buffer is null");
        return PLC_ERR_ARGUMENT;
    }
    source[0] = '\0';

    for (rung_index = 0; rung_index < PLC_MODEL_RUNGS; ++rung_index) {
        const PlcRung *rung = &project->rungs[rung_index];
        char coil_address[16];
        const char *coil_op;
        int emitted;

        if (rung->coil == PLC_COIL_NONE) {
            continue;
        }
        any_coil = 1;

        emitted = emit_chain(rung, rung->chain, (int)PLC_MODEL_CONTACTS,
                             source, capacity, &used, 0u, diag);
        if (emitted < 0) {
            return diag != NULL ? diag->status : PLC_ERR_OPERAND;
        }
        if (emitted == 0 &&
            !append_line(source, capacity, &used, "LD M8000\n")) {
            set_diag(diag, PLC_ERR_OPERAND, 0, "program text too long");
            return PLC_ERR_OPERAND;
        }

        format_address(rung->coil_device, rung->coil_address, coil_address,
                       sizeof(coil_address));
        if (rung->coil == PLC_COIL_TON) {
            if (!append_line(source, capacity, &used, "TON %s %u\n",
                             coil_address, (unsigned)rung->coil_time_ms)) {
                set_diag(diag, PLC_ERR_OPERAND, 0, "program text too long");
                return PLC_ERR_OPERAND;
            }
        } else {
            coil_op = rung->coil == PLC_COIL_OUT ? "OUT" :
                      rung->coil == PLC_COIL_SET ? "SET" : "RST";
            if (!append_line(source, capacity, &used, "%s %s\n", coil_op,
                             coil_address)) {
                set_diag(diag, PLC_ERR_OPERAND, 0, "program text too long");
                return PLC_ERR_OPERAND;
            }
        }
    }

    if (!any_coil) {
        set_diag(diag, PLC_ERR_OPERAND, 0, "add at least one output coil");
        return PLC_ERR_OPERAND;
    }
    return PLC_OK;
}
