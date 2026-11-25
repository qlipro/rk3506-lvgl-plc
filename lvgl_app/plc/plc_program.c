#include "plc_program.h"

#include "plc_json.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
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

static const char *device_name(PlcDevice device)
{
    switch (device) {
    case PLC_DEV_X:
        return "X";
    case PLC_DEV_Y:
        return "Y";
    case PLC_DEV_M:
        return "M";
    case PLC_DEV_T:
        return "T";
    default:
        return "X";
    }
}

static PlcStatus device_from_name(const char *name, PlcDevice *device)
{
    if (strcmp(name, "X") == 0) {
        *device = PLC_DEV_X;
    } else if (strcmp(name, "Y") == 0) {
        *device = PLC_DEV_Y;
    } else if (strcmp(name, "M") == 0) {
        *device = PLC_DEV_M;
    } else if (strcmp(name, "T") == 0) {
        *device = PLC_DEV_T;
    } else {
        return PLC_ERR_OPERAND;
    }
    return PLC_OK;
}

static const char *coil_name(PlcCoilType coil)
{
    switch (coil) {
    case PLC_COIL_NONE:
        return "none";
    case PLC_COIL_OUT:
        return "out";
    case PLC_COIL_SET:
        return "set";
    case PLC_COIL_RST:
        return "rst";
    case PLC_COIL_TON:
        return "ton";
    default:
        return "none";
    }
}

static PlcStatus coil_from_name(const char *name, PlcCoilType *coil)
{
    if (strcmp(name, "none") == 0) {
        *coil = PLC_COIL_NONE;
    } else if (strcmp(name, "out") == 0) {
        *coil = PLC_COIL_OUT;
    } else if (strcmp(name, "set") == 0) {
        *coil = PLC_COIL_SET;
    } else if (strcmp(name, "rst") == 0) {
        *coil = PLC_COIL_RST;
    } else if (strcmp(name, "ton") == 0) {
        *coil = PLC_COIL_TON;
    } else {
        return PLC_ERR_OPERAND;
    }
    return PLC_OK;
}

static const char *contact_name(PlcContactType type)
{
    switch (type) {
    case PLC_CONTACT_EMPTY:
        return "empty";
    case PLC_CONTACT_NO:
        return "no";
    case PLC_CONTACT_NC:
        return "nc";
    default:
        return "empty";
    }
}

static PlcStatus contact_from_name(const char *name, PlcContactType *type)
{
    if (strcmp(name, "empty") == 0) {
        *type = PLC_CONTACT_EMPTY;
    } else if (strcmp(name, "no") == 0) {
        *type = PLC_CONTACT_NO;
    } else if (strcmp(name, "nc") == 0) {
        *type = PLC_CONTACT_NC;
    } else {
        return PLC_ERR_OPERAND;
    }
    return PLC_OK;
}

/* ---------- model helpers ---------- */

void plc_rung_clear(PlcRung *rung)
{
    if (rung == NULL) {
        return;
    }
    memset(rung, 0, sizeof(*rung));
    rung->coil = PLC_COIL_NONE;
    rung->view_block = PLC_NO_BLOCK;
}

void plc_slot_clear(PlcRung *rung, PlcSlot *slot)
{
    if (rung == NULL || slot == NULL) {
        return;
    }
    if (slot->kind == PLC_SLOT_BLOCK) {
        plc_rung_free_block(rung, slot->block);
    }
    memset(slot, 0, sizeof(*slot));
}

uint8_t plc_rung_add_block(PlcRung *rung, PlcSlot *slot)
{
    uint8_t index;

    if (rung == NULL || slot == NULL) {
        return PLC_NO_BLOCK;
    }
    for (index = 0; index < PLC_MODEL_BLOCKS; ++index) {
        if (!rung->blocks[index].used) {
            break;
        }
    }
    if (index >= PLC_MODEL_BLOCKS) {
        return PLC_NO_BLOCK;
    }
    plc_slot_clear(rung, slot);
    memset(&rung->blocks[index], 0, sizeof(rung->blocks[index]));
    rung->blocks[index].used = 1;
    rung->blocks[index].parent = PLC_NO_BLOCK;
    slot->kind = PLC_SLOT_BLOCK;
    slot->block = index;
    return index;
}

void plc_rung_free_block(PlcRung *rung, uint8_t block)
{
    size_t branch;
    size_t column;

    if (rung == NULL || block >= PLC_MODEL_BLOCKS || !rung->blocks[block].used) {
        return;
    }
    for (branch = 0; branch < PLC_MODEL_BRANCHES; ++branch) {
        for (column = 0; column < PLC_MODEL_CONTACTS; ++column) {
            PlcSlot *slot = &rung->blocks[block].branches[branch][column];

            if (slot->kind == PLC_SLOT_BLOCK) {
                plc_rung_free_block(rung, slot->block);
                memset(slot, 0, sizeof(*slot));
            }
        }
    }
    memset(&rung->blocks[block], 0, sizeof(rung->blocks[block]));
}

static void view_set_contact(PlcRung *rung, size_t branch, size_t column,
                             const PlcContactCell *cell)
{
    rung->branches[branch].contacts[column] = *cell;
    rung->view_kind[branch][column] = PLC_SLOT_CONTACT;
}

void plc_rung_flatten(PlcRung *rung, uint8_t view_block)
{
    size_t branch;
    size_t column;

    if (rung == NULL) {
        return;
    }
    memset(rung->branches, 0, sizeof(rung->branches));
    memset(rung->view_kind, 0, sizeof(rung->view_kind));
    rung->view_block = PLC_NO_BLOCK;

    if (view_block < PLC_MODEL_BLOCKS && rung->blocks[view_block].used) {
        rung->view_block = view_block;
        for (branch = 0; branch < PLC_MODEL_BRANCHES; ++branch) {
            for (column = 0; column < PLC_MODEL_CONTACTS; ++column) {
                const PlcSlot *slot = &rung->blocks[view_block]
                                           .branches[branch][column];

                if (slot->kind == PLC_SLOT_CONTACT) {
                    PlcContactCell cell;

                    cell.type = (PlcContactType)slot->type;
                    cell.device = (PlcDevice)slot->device;
                    cell.address = slot->address;
                    view_set_contact(rung, branch, column, &cell);
                } else if (slot->kind == PLC_SLOT_BLOCK) {
                    rung->view_kind[branch][column] = PLC_SLOT_BLOCK;
                }
            }
        }
        return;
    }

    /* Root view: row A is the rung chain; a parallel block is shown inline on
     * rows A/B when both branches are single contacts, otherwise as a badge. */
    for (column = 0; column < PLC_MODEL_CONTACTS; ++column) {
        const PlcSlot *slot = &rung->chain[column];

        if (slot->kind == PLC_SLOT_CONTACT) {
            PlcContactCell cell;

            cell.type = (PlcContactType)slot->type;
            cell.device = (PlcDevice)slot->device;
            cell.address = slot->address;
            view_set_contact(rung, 0, column, &cell);
        } else if (slot->kind == PLC_SLOT_BLOCK) {
            PlcContactCell row0;
            PlcContactCell row1;

            if (plc_block_inline_pair(rung, slot->block, &row0, &row1)) {
                if (row0.type != PLC_CONTACT_EMPTY) {
                    view_set_contact(rung, 0, column, &row0);
                }
                if (row1.type != PLC_CONTACT_EMPTY) {
                    view_set_contact(rung, 1, column, &row1);
                }
            } else {
                rung->view_kind[0][column] = PLC_SLOT_BLOCK;
            }
        }
    }
}

/* The editor writes contact fields into the projection; a cell is a nested
 * block only when it was projected as one. */
static int view_cell_kind(const PlcRung *rung, size_t branch, size_t column)
{
    if (rung->view_kind[branch][column] == PLC_SLOT_BLOCK) {
        return PLC_SLOT_BLOCK;
    }
    return rung->branches[branch].contacts[column].type != PLC_CONTACT_EMPTY ?
               PLC_SLOT_CONTACT :
               PLC_SLOT_EMPTY;
}

static void commit_cell(PlcSlot *slot, const PlcContactCell *cell)
{
    slot->kind = PLC_SLOT_CONTACT;
    slot->type = (uint8_t)cell->type;
    slot->device = (uint8_t)cell->device;
    slot->address = cell->address;
}

void plc_rung_commit(PlcRung *rung)
{
    size_t column;

    if (rung == NULL) {
        return;
    }
    if (rung->view_block != PLC_NO_BLOCK &&
        rung->view_block < PLC_MODEL_BLOCKS &&
        rung->blocks[rung->view_block].used) {
        uint8_t block = rung->view_block;
        size_t branch;

        for (branch = 0; branch < PLC_MODEL_BRANCHES; ++branch) {
            for (column = 0; column < PLC_MODEL_CONTACTS; ++column) {
                PlcSlot *slot = &rung->blocks[block].branches[branch][column];

                if (view_cell_kind(rung, branch, column) == PLC_SLOT_BLOCK) {
                    continue; /* nested block, edited at its own level */
                }
                if (view_cell_kind(rung, branch, column) == PLC_SLOT_CONTACT) {
                    commit_cell(slot, &rung->branches[branch].contacts[column]);
                } else if (slot->kind == PLC_SLOT_CONTACT) {
                    memset(slot, 0, sizeof(*slot));
                }
            }
        }
        return;
    }

    for (column = 0; column < PLC_MODEL_CONTACTS; ++column) {
        PlcSlot *slot = &rung->chain[column];
        const PlcContactCell *row0 = &rung->branches[0].contacts[column];
        const PlcContactCell *row1 = &rung->branches[1].contacts[column];
        int kind0 = view_cell_kind(rung, 0, column);
        int kind1 = view_cell_kind(rung, 1, column);

        if (kind0 == PLC_SLOT_BLOCK) {
            continue; /* nested block, edited at its own level */
        }
        if (kind0 == PLC_SLOT_CONTACT && kind1 == PLC_SLOT_CONTACT) {
            uint8_t block = slot->block;

            if (slot->kind != PLC_SLOT_BLOCK || block >= PLC_MODEL_BLOCKS ||
                !rung->blocks[block].used) {
                block = plc_rung_add_block(rung, slot);
                if (block == PLC_NO_BLOCK) {
                    continue;
                }
            }
            memset(rung->blocks[block].branches, 0,
                   sizeof(rung->blocks[block].branches));
            commit_cell(&rung->blocks[block].branches[0][0], row0);
            commit_cell(&rung->blocks[block].branches[1][0], row1);
        } else if (slot->kind == PLC_SLOT_BLOCK &&
                   (kind0 == PLC_SLOT_CONTACT || kind1 == PLC_SLOT_CONTACT)) {
            /* A pair with only one branch filled is still a block; keep it so
             * the empty branch stays available for the next contact. */
            uint8_t block = slot->block;

            if (block >= PLC_MODEL_BLOCKS || !rung->blocks[block].used) {
                continue;
            }
            memset(rung->blocks[block].branches, 0,
                   sizeof(rung->blocks[block].branches));
            if (kind0 == PLC_SLOT_CONTACT) {
                commit_cell(&rung->blocks[block].branches[0][0], row0);
            }
            if (kind1 == PLC_SLOT_CONTACT) {
                commit_cell(&rung->blocks[block].branches[1][0], row1);
            }
        } else if (kind0 == PLC_SLOT_CONTACT) {
            plc_slot_clear(rung, slot);
            commit_cell(slot, row0);
        } else if (kind1 == PLC_SLOT_CONTACT) {
            plc_slot_clear(rung, slot);
            commit_cell(slot, row1);
        } else {
            plc_slot_clear(rung, slot);
        }
    }
}

uint8_t plc_rung_root_block(PlcRung *rung)
{
    PlcSlot saved[PLC_MODEL_CONTACTS];
    uint8_t block;
    size_t column;
    int rest_empty = 1;

    if (rung == NULL) {
        return PLC_NO_BLOCK;
    }
    if (rung->chain[0].kind == PLC_SLOT_BLOCK) {
        for (column = 1; column < PLC_MODEL_CONTACTS; ++column) {
            if (rung->chain[column].kind != PLC_SLOT_EMPTY) {
                rest_empty = 0;
                break;
            }
        }
        if (rest_empty && rung->blocks[rung->chain[0].block].used) {
            return rung->chain[0].block;
        }
    }

    /* Move the chain into branch A of a new root block. Branch B stays empty,
     * which compiles to exactly the same logic. */
    memcpy(saved, rung->chain, sizeof(saved));
    memset(rung->chain, 0, sizeof(rung->chain));
    block = plc_rung_add_block(rung, &rung->chain[0]);
    if (block == PLC_NO_BLOCK) {
        memcpy(rung->chain, saved, sizeof(saved));
        return PLC_NO_BLOCK;
    }
    for (column = 0; column < PLC_MODEL_CONTACTS; ++column) {
        rung->blocks[block].branches[0][column] = saved[column];
    }
    return block;
}

size_t plc_rung_contact_count(const PlcRung *rung)
{
    size_t branch;
    size_t column;
    size_t count = 0;
    uint8_t block;

    if (rung == NULL) {
        return 0;
    }
    for (column = 0; column < PLC_MODEL_CONTACTS; ++column) {
        if (rung->chain[column].kind == PLC_SLOT_CONTACT) {
            ++count;
        }
    }
    for (block = 0; block < PLC_MODEL_BLOCKS; ++block) {
        if (!rung->blocks[block].used) {
            continue;
        }
        for (branch = 0; branch < PLC_MODEL_BRANCHES; ++branch) {
            for (column = 0; column < PLC_MODEL_CONTACTS; ++column) {
                if (rung->blocks[block].branches[branch][column].kind ==
                    PLC_SLOT_CONTACT) {
                    ++count;
                }
            }
        }
    }
    return count;
}

size_t plc_block_branch_count(const PlcRung *rung, uint8_t block, size_t branch)
{
    size_t column;
    size_t count = 0;

    if (rung == NULL || block >= PLC_MODEL_BLOCKS || !rung->blocks[block].used ||
        branch >= PLC_MODEL_BRANCHES) {
        return 0;
    }
    for (column = 0; column < PLC_MODEL_CONTACTS; ++column) {
        if (rung->blocks[block].branches[branch][column].kind ==
            PLC_SLOT_CONTACT) {
            ++count;
        }
    }
    return count;
}

int plc_block_inline_pair(const PlcRung *rung, uint8_t block,
                          PlcContactCell *row0, PlcContactCell *row1)
{
    size_t branch;
    size_t column;
    PlcContactCell cells[PLC_MODEL_BRANCHES];

    if (rung == NULL || block >= PLC_MODEL_BLOCKS || !rung->blocks[block].used) {
        return 0;
    }
    for (branch = 0; branch < PLC_MODEL_BRANCHES; ++branch) {
        size_t count = 0;

        memset(&cells[branch], 0, sizeof(cells[branch]));
        for (column = 0; column < PLC_MODEL_CONTACTS; ++column) {
            const PlcSlot *slot = &rung->blocks[block].branches[branch][column];

            if (slot->kind == PLC_SLOT_EMPTY) {
                continue;
            }
            if (slot->kind != PLC_SLOT_CONTACT || ++count > 1u) {
                return 0; /* nested block or a longer chain */
            }
            cells[branch].type = (PlcContactType)slot->type;
            cells[branch].device = (PlcDevice)slot->device;
            cells[branch].address = slot->address;
        }
    }
    if (row0 != NULL) {
        *row0 = cells[0];
    }
    if (row1 != NULL) {
        *row1 = cells[1];
    }
    return 1;
}

/* ---------- helpers for building JSON ---------- */

static void add_string_field(PlcJsonValue *object, const char *key,
                             const char *value)
{
    plc_json_object_add(object, key, plc_json_new_string(value));
}

static void add_number_field(PlcJsonValue *object, const char *key,
                             double value)
{
    plc_json_object_add(object, key, plc_json_new_number(value));
}

static PlcJsonValue *slot_to_json(const PlcRung *rung, const PlcSlot *slot);

static PlcJsonValue *block_to_json(const PlcRung *rung, uint8_t block)
{
    PlcJsonValue *object = plc_json_new_object();
    PlcJsonValue *branches = plc_json_new_array();
    size_t branch;
    size_t column;

    if (object == NULL || branches == NULL) {
        plc_json_free(object);
        plc_json_free(branches);
        return NULL;
    }
    for (branch = 0; branch < PLC_MODEL_BRANCHES; ++branch) {
        PlcJsonValue *chain = plc_json_new_array();

        if (chain == NULL) {
            continue;
        }
        for (column = 0; column < PLC_MODEL_CONTACTS; ++column) {
            const PlcSlot *slot = &rung->blocks[block].branches[branch][column];
            PlcJsonValue *entry;

            if (slot->kind == PLC_SLOT_EMPTY) {
                continue;
            }
            entry = slot_to_json(rung, slot);
            if (entry != NULL) {
                plc_json_array_add(chain, entry);
            }
        }
        plc_json_array_add(branches, chain);
    }
    plc_json_object_add(object, "branches", branches);
    return object;
}

static PlcJsonValue *slot_to_json(const PlcRung *rung, const PlcSlot *slot)
{
    PlcJsonValue *object;

    if (slot->kind == PLC_SLOT_BLOCK) {
        return block_to_json(rung, slot->block);
    }
    object = plc_json_new_object();
    if (object == NULL) {
        return NULL;
    }
    add_string_field(object, "type",
                     contact_name((PlcContactType)slot->type));
    add_string_field(object, "device", device_name((PlcDevice)slot->device));
    add_number_field(object, "address", (double)slot->address);
    return object;
}

static PlcJsonValue *coil_to_json(const PlcRung *rung)
{
    PlcJsonValue *object = plc_json_new_object();

    if (object == NULL) {
        return NULL;
    }
    add_string_field(object, "type", coil_name(rung->coil));
    add_string_field(object, "device", device_name(rung->coil_device));
    add_number_field(object, "address", (double)rung->coil_address);
    add_number_field(object, "time_ms", (double)rung->coil_time_ms);
    return object;
}

static PlcJsonValue *rung_to_json(const PlcRung *rung)
{
    PlcJsonValue *object = plc_json_new_object();
    PlcJsonValue *chain = plc_json_new_array();
    size_t column;

    if (object == NULL || chain == NULL) {
        plc_json_free(object);
        plc_json_free(chain);
        return NULL;
    }
    for (column = 0; column < PLC_MODEL_CONTACTS; ++column) {
        const PlcSlot *slot = &rung->chain[column];
        PlcJsonValue *entry;

        if (slot->kind == PLC_SLOT_EMPTY) {
            continue;
        }
        entry = slot_to_json(rung, slot);
        if (entry != NULL) {
            plc_json_array_add(chain, entry);
        }
    }
    plc_json_object_add(object, "chain", chain);

    {
        PlcJsonValue *coil = coil_to_json(rung);

        if (coil != NULL) {
            plc_json_object_add(object, "coil", coil);
        }
    }
    return object;
}

/* ---------- helpers for reading JSON ---------- */

static PlcStatus contact_from_json(PlcContactCell *cell,
                                   const PlcJsonValue *object,
                                   PlcDiagnostic *diag, uint32_t line)
{
    const PlcJsonValue *type_value = plc_json_object_get(object, "type");
    const char *type_name = plc_json_get_string(type_value);

    if (type_name == NULL) {
        set_diag(diag, PLC_ERR_OPERAND, line, "contact is missing 'type'");
        return PLC_ERR_OPERAND;
    }
    {
        PlcStatus status = contact_from_name(type_name, &cell->type);

        if (status != PLC_OK) {
            set_diag(diag, PLC_ERR_OPERAND, line,
                     "unknown contact type '%s'", type_name);
            return status;
        }
    }
    {
        const PlcJsonValue *device_value =
            plc_json_object_get(object, "device");
        const char *device_name_text = plc_json_get_string(device_value);

        if (device_name_text == NULL) {
            set_diag(diag, PLC_ERR_OPERAND, line,
                     "contact is missing 'device'");
            return PLC_ERR_OPERAND;
        }
        {
            PlcStatus status =
                device_from_name(device_name_text, &cell->device);

            if (status != PLC_OK) {
                set_diag(diag, PLC_ERR_OPERAND, line,
                         "unknown contact device '%s'", device_name_text);
                return status;
            }
        }
    }
    {
        double address =
            plc_json_get_number(plc_json_object_get(object, "address"));

        if (address < 0.0 || address > 65535.0) {
            set_diag(diag, PLC_ERR_ADDRESS, line,
                     "contact address out of range");
            return PLC_ERR_ADDRESS;
        }
        cell->address = (uint16_t)address;
    }
    return PLC_OK;
}

static PlcStatus slot_from_json(PlcRung *rung, PlcSlot *slot,
                                const PlcJsonValue *object,
                                PlcDiagnostic *diag, uint32_t line);

static PlcStatus block_from_json(PlcRung *rung, uint8_t block,
                                 const PlcJsonValue *object,
                                 PlcDiagnostic *diag, uint32_t line)
{
    const PlcJsonValue *branches;
    size_t index;

    branches = plc_json_object_get(object, "branches");
    if (branches == NULL || branches->type != PLC_JSON_ARRAY) {
        set_diag(diag, PLC_ERR_OPERAND, line,
                 "block is missing a 'branches' array");
        return PLC_ERR_OPERAND;
    }
    if (plc_json_array_size(branches) > PLC_MODEL_BRANCHES) {
        set_diag(diag, PLC_ERR_OPERAND, line, "too many branches in block");
        return PLC_ERR_OPERAND;
    }
    for (index = 0; index < plc_json_array_size(branches); ++index) {
        const PlcJsonValue *chain = plc_json_array_at(branches, index);
        size_t position;

        if (chain == NULL || chain->type != PLC_JSON_ARRAY) {
            set_diag(diag, PLC_ERR_OPERAND, line,
                     "branch entry is not an array");
            return PLC_ERR_OPERAND;
        }
        if (plc_json_array_size(chain) > PLC_MODEL_CONTACTS) {
            set_diag(diag, PLC_ERR_OPERAND, line,
                     "branch has too many elements");
            return PLC_ERR_OPERAND;
        }
        for (position = 0; position < plc_json_array_size(chain); ++position) {
            PlcStatus status = slot_from_json(
                rung, &rung->blocks[block].branches[index][position],
                plc_json_array_at(chain, position), diag, line);

            if (status != PLC_OK) {
                return status;
            }
        }
    }
    return PLC_OK;
}

static PlcStatus slot_from_json(PlcRung *rung, PlcSlot *slot,
                                const PlcJsonValue *object,
                                PlcDiagnostic *diag, uint32_t line)
{
    PlcContactCell cell;
    PlcStatus status;

    if (object == NULL || object->type != PLC_JSON_OBJECT) {
        set_diag(diag, PLC_ERR_OPERAND, line, "slot entry is not an object");
        return PLC_ERR_OPERAND;
    }
    if (plc_json_object_get(object, "branches") != NULL) {
        uint8_t block = plc_rung_add_block(rung, slot);

        if (block == PLC_NO_BLOCK) {
            set_diag(diag, PLC_ERR_OPERAND, line,
                     "too many nested blocks in rung");
            return PLC_ERR_OPERAND;
        }
        status = block_from_json(rung, block, object, diag, line);
        if (status != PLC_OK) {
            plc_rung_free_block(rung, block);
            memset(slot, 0, sizeof(*slot));
            return status;
        }
        return PLC_OK;
    }
    memset(&cell, 0, sizeof(cell));
    status = contact_from_json(&cell, object, diag, line);
    if (status != PLC_OK) {
        return status;
    }
    if (cell.type == PLC_CONTACT_EMPTY) {
        memset(slot, 0, sizeof(*slot));
        return PLC_OK;
    }
    slot->kind = PLC_SLOT_CONTACT;
    slot->type = (uint8_t)cell.type;
    slot->device = (uint8_t)cell.device;
    slot->address = cell.address;
    return PLC_OK;
}

static PlcStatus coil_from_json(PlcRung *rung, const PlcJsonValue *object,
                                PlcDiagnostic *diag, uint32_t line)
{
    const PlcJsonValue *type_value = plc_json_object_get(object, "type");
    const char *type_name = plc_json_get_string(type_value);

    if (type_name == NULL) {
        set_diag(diag, PLC_ERR_OPERAND, line, "coil is missing 'type'");
        return PLC_ERR_OPERAND;
    }
    {
        PlcStatus status = coil_from_name(type_name, &rung->coil);

        if (status != PLC_OK) {
            set_diag(diag, PLC_ERR_OPERAND, line,
                     "unknown coil type '%s'", type_name);
            return status;
        }
    }
    {
        const PlcJsonValue *device_value =
            plc_json_object_get(object, "device");
        const char *device_name_text = plc_json_get_string(device_value);

        if (device_name_text == NULL) {
            set_diag(diag, PLC_ERR_OPERAND, line, "coil is missing 'device'");
            return PLC_ERR_OPERAND;
        }
        {
            PlcStatus status =
                device_from_name(device_name_text, &rung->coil_device);

            if (status != PLC_OK) {
                set_diag(diag, PLC_ERR_OPERAND, line,
                         "unknown coil device '%s'", device_name_text);
                return status;
            }
        }
    }
    rung->coil_address = (uint16_t)plc_json_get_number(
        plc_json_object_get(object, "address"));
    rung->coil_time_ms = (uint32_t)plc_json_get_number(
        plc_json_object_get(object, "time_ms"));
    return PLC_OK;
}

static PlcStatus rung_from_json(PlcRung *rung, const PlcJsonValue *object,
                                PlcDiagnostic *diag, uint32_t line)
{
    const PlcJsonValue *chain;
    size_t index;
    size_t position = 0;

    plc_rung_clear(rung);

    chain = plc_json_object_get(object, "chain");
    if (chain == NULL || chain->type != PLC_JSON_ARRAY) {
        set_diag(diag, PLC_ERR_OPERAND, line,
                 "rung is missing a 'chain' array");
        return PLC_ERR_OPERAND;
    }
    if (plc_json_array_size(chain) > PLC_MODEL_CONTACTS) {
        set_diag(diag, PLC_ERR_OPERAND, line, "rung chain is too long");
        return PLC_ERR_OPERAND;
    }
    for (index = 0; index < plc_json_array_size(chain); ++index) {
        PlcStatus status = slot_from_json(
            rung, &rung->chain[position], plc_json_array_at(chain, index),
            diag, line);

        if (status != PLC_OK) {
            return status;
        }
        if (rung->chain[position].kind != PLC_SLOT_EMPTY) {
            ++position;
        }
    }

    {
        const PlcJsonValue *coil = plc_json_object_get(object, "coil");

        if (coil != NULL && coil->type == PLC_JSON_OBJECT) {
            PlcStatus status = coil_from_json(rung, coil, diag, line);

            if (status != PLC_OK) {
                return status;
            }
        }
    }
    return PLC_OK;
}

/* ---------- public API ---------- */

void plc_project_init(PlcProject *project)
{
    size_t rung;

    if (project == NULL) {
        return;
    }
    memset(project, 0, sizeof(*project));
    (void)snprintf(project->format, sizeof(project->format), "%s",
                   PLC_PROJECT_FORMAT);
    project->version = PLC_PROJECT_VERSION;
    (void)snprintf(project->dialect, sizeof(project->dialect), "h5u");
    project->scan_ms = 20u;
    for (rung = 0; rung < PLC_MODEL_RUNGS; ++rung) {
        plc_rung_clear(&project->rungs[rung]);
    }
}

/* ---------- checksum ---------- */

static uint32_t checksum_text(uint32_t hash, const char *text)
{
    const uint32_t kMix = 16777619u;
    const uint8_t *cursor;

    for (cursor = (const uint8_t *)text; *cursor != '\0'; ++cursor) {
        hash ^= *cursor;
        hash *= kMix;
    }
    hash ^= 0xFFu;
    hash *= kMix;
    return hash;
}

static uint32_t checksum_slot(uint32_t hash, const PlcRung *rung,
                              const PlcSlot *slot, unsigned depth)
{
    const uint32_t kMix = 16777619u;
    size_t branch;
    size_t column;

    hash ^= slot->kind;
    hash *= kMix;
    if (slot->kind == PLC_SLOT_BLOCK && depth < PLC_MODEL_BLOCKS) {
        for (branch = 0; branch < PLC_MODEL_BRANCHES; ++branch) {
            for (column = 0; column < PLC_MODEL_CONTACTS; ++column) {
                hash = checksum_slot(
                    hash, rung,
                    &rung->blocks[slot->block].branches[branch][column],
                    depth + 1u);
            }
        }
        return hash;
    }
    if (slot->kind != PLC_SLOT_CONTACT) {
        return hash;
    }
    hash ^= slot->type;
    hash *= kMix;
    hash ^= slot->device;
    hash *= kMix;
    hash ^= slot->address;
    hash *= kMix;
    return hash;
}

static uint32_t project_checksum_build(const PlcProject *project,
                                       uint32_t hash_version,
                                       int include_empty)
{
    const uint32_t kMix = 16777619u;
    uint32_t hash = 2166136261u;
    size_t rung;
    size_t column;

    hash = checksum_text(hash, project->format);
    hash ^= hash_version;
    hash *= kMix;
    hash = checksum_text(hash, project->dialect);
    hash = checksum_text(hash, project->name);
    hash ^= project->scan_ms;
    hash *= kMix;

    for (rung = 0; rung < PLC_MODEL_RUNGS; ++rung) {
        const PlcRung *rung_model = &project->rungs[rung];

        hash ^= (uint32_t)rung_model->coil;
        hash *= kMix;
        hash ^= (uint32_t)rung_model->coil_device;
        hash *= kMix;
        hash ^= rung_model->coil_address;
        hash *= kMix;
        hash ^= rung_model->coil_time_ms;
        hash *= kMix;

        for (column = 0; column < PLC_MODEL_CONTACTS; ++column) {
            const PlcSlot *slot = &rung_model->chain[column];

            if (!include_empty && slot->kind == PLC_SLOT_EMPTY) {
                continue;
            }
            hash = checksum_slot(hash, rung_model, slot, 0u);
        }
    }
    return hash;
}

uint32_t plc_project_checksum(const PlcProject *project)
{
    return project_checksum_build(project, PLC_PROJECT_VERSION, 0);
}

/* ---------- legacy (v1..v3) layout ---------- */

typedef struct {
    PlcContactCell contacts[PLC_MODEL_BRANCHES][PLC_MODEL_CONTACTS];
    uint8_t mode; /* 1 = columns, 0 = legacy */
    PlcCoilType coil;
    PlcDevice coil_device;
    uint16_t coil_address;
    uint32_t coil_time_ms;
} LegacyRung;

typedef struct {
    LegacyRung rungs[PLC_MODEL_RUNGS];
} LegacyProject;

static uint32_t legacy_checksum(const PlcProject *meta,
                                const LegacyProject *legacy,
                                uint32_t hash_version, int include_empty)
{
    const uint32_t kMix = 16777619u;
    uint32_t hash = 2166136261u;
    size_t rung;
    size_t branch;
    size_t column;

    hash = checksum_text(hash, meta->format);
    hash ^= hash_version;
    hash *= kMix;
    hash = checksum_text(hash, meta->dialect);
    hash = checksum_text(hash, meta->name);
    hash ^= meta->scan_ms;
    hash *= kMix;

    for (rung = 0; rung < PLC_MODEL_RUNGS; ++rung) {
        const LegacyRung *r = &legacy->rungs[rung];

        hash ^= (uint32_t)r->coil;
        hash *= kMix;
        hash ^= (uint32_t)r->coil_device;
        hash *= kMix;
        hash ^= r->coil_address;
        hash *= kMix;
        hash ^= r->coil_time_ms;
        hash *= kMix;

        if (hash_version >= PLC_PROJECT_VERSION_V3) {
            hash ^= r->mode;
            hash *= kMix;
        }
        for (branch = 0; branch < PLC_MODEL_BRANCHES; ++branch) {
            for (column = 0; column < PLC_MODEL_CONTACTS; ++column) {
                const PlcContactCell *cell = &r->contacts[branch][column];

                if (!include_empty && cell->type == PLC_CONTACT_EMPTY) {
                    continue;
                }
                hash ^= (uint32_t)cell->type;
                hash *= kMix;
                hash ^= (uint32_t)cell->device;
                hash *= kMix;
                hash ^= cell->address;
                hash *= kMix;
            }
        }
    }
    return hash;
}

static PlcStatus legacy_rung_from_json(LegacyRung *rung,
                                       const PlcJsonValue *object,
                                       PlcDiagnostic *diag, uint32_t line,
                                       uint8_t default_mode)
{
    const PlcJsonValue *branches;
    const PlcJsonValue *mode_value;
    const char *mode_name;
    size_t index;

    memset(rung, 0, sizeof(*rung));
    rung->mode = default_mode;

    mode_value = plc_json_object_get(object, "mode");
    mode_name = plc_json_get_string(mode_value);
    if (mode_name != NULL) {
        if (strcmp(mode_name, "columns") == 0) {
            rung->mode = 1;
        } else if (strcmp(mode_name, "legacy") == 0) {
            rung->mode = 0;
        } else {
            set_diag(diag, PLC_ERR_OPERAND, line, "unknown rung mode '%s'",
                     mode_name);
            return PLC_ERR_OPERAND;
        }
    }

    branches = plc_json_object_get(object, "branches");
    if (branches == NULL || branches->type != PLC_JSON_ARRAY) {
        set_diag(diag, PLC_ERR_OPERAND, line,
                 "rung is missing a 'branches' array");
        return PLC_ERR_OPERAND;
    }
    if (plc_json_array_size(branches) > PLC_MODEL_BRANCHES) {
        set_diag(diag, PLC_ERR_OPERAND, line, "too many branches in rung");
        return PLC_ERR_OPERAND;
    }
    for (index = 0; index < plc_json_array_size(branches); ++index) {
        const PlcJsonValue *branch = plc_json_array_at(branches, index);
        const PlcJsonValue *contacts;
        size_t position;

        if (branch == NULL || branch->type != PLC_JSON_OBJECT) {
            set_diag(diag, PLC_ERR_OPERAND, line,
                     "branch entry is not an object");
            return PLC_ERR_OPERAND;
        }
        contacts = plc_json_object_get(branch, "contacts");
        if (contacts == NULL || contacts->type != PLC_JSON_ARRAY) {
            set_diag(diag, PLC_ERR_OPERAND, line,
                     "branch is missing a 'contacts' array");
            return PLC_ERR_OPERAND;
        }
        for (position = 0; position < plc_json_array_size(contacts);
             ++position) {
            const PlcJsonValue *entry = plc_json_array_at(contacts, position);
            double column;
            PlcStatus status;

            if (entry == NULL || entry->type != PLC_JSON_OBJECT) {
                set_diag(diag, PLC_ERR_OPERAND, line,
                         "contact entry is not an object");
                return PLC_ERR_OPERAND;
            }
            column = plc_json_get_number(
                plc_json_object_get(entry, "col"));
            if (column < 0.0 || column >= (double)PLC_MODEL_CONTACTS) {
                set_diag(diag, PLC_ERR_ADDRESS, line,
                         "contact column out of range");
                return PLC_ERR_ADDRESS;
            }
            status = contact_from_json(
                &rung->contacts[index][(size_t)column], entry, diag, line);
            if (status != PLC_OK) {
                return status;
            }
        }
    }

    {
        const PlcJsonValue *coil = plc_json_object_get(object, "coil");

        if (coil != NULL && coil->type == PLC_JSON_OBJECT) {
            PlcRung scratch;

            plc_rung_clear(&scratch);
            {
                PlcStatus status = coil_from_json(&scratch, coil, diag, line);

                if (status != PLC_OK) {
                    return status;
                }
            }
            rung->coil = scratch.coil;
            rung->coil_device = scratch.coil_device;
            rung->coil_address = scratch.coil_address;
            rung->coil_time_ms = scratch.coil_time_ms;
        }
    }
    return PLC_OK;
}

/* Convert the pre-v4 layout into the chain/block model without changing the
 * logic. */
static void legacy_rung_to_model(const LegacyRung *src, PlcRung *dst)
{
    size_t branch;
    size_t column;
    int rows_used = 0;

    plc_rung_clear(dst);
    dst->coil = src->coil;
    dst->coil_device = src->coil_device;
    dst->coil_address = src->coil_address;
    dst->coil_time_ms = src->coil_time_ms;

    for (branch = 0; branch < PLC_MODEL_BRANCHES; ++branch) {
        for (column = 0; column < PLC_MODEL_CONTACTS; ++column) {
            if (src->contacts[branch][column].type != PLC_CONTACT_EMPTY) {
                rows_used |= 1 << branch;
                break;
            }
        }
    }

    if (rows_used == 0) {
        return;
    }

    if (src->mode == 0 && rows_used == 3) {
        /* Legacy A+B: two complete chains in parallel. Put the whole thing
         * into one block so the rung can still show both rows. */
        PlcSlot *slot = &dst->chain[0];
        uint8_t block = plc_rung_add_block(dst, slot);

        if (block == PLC_NO_BLOCK) {
            return;
        }
        for (branch = 0; branch < PLC_MODEL_BRANCHES; ++branch) {
            for (column = 0; column < PLC_MODEL_CONTACTS; ++column) {
                const PlcContactCell *cell = &src->contacts[branch][column];

                if (cell->type == PLC_CONTACT_EMPTY) {
                    continue;
                }
                dst->blocks[block].branches[branch][column].kind =
                    PLC_SLOT_CONTACT;
                dst->blocks[block].branches[branch][column].type =
                    (uint8_t)cell->type;
                dst->blocks[block].branches[branch][column].device =
                    (uint8_t)cell->device;
                dst->blocks[block].branches[branch][column].address =
                    cell->address;
            }
        }
        return;
    }

    for (column = 0; column < PLC_MODEL_CONTACTS; ++column) {
        const PlcContactCell *row0 = &src->contacts[0][column];
        const PlcContactCell *row1 = &src->contacts[1][column];
        int has0 = row0->type != PLC_CONTACT_EMPTY;
        int has1 = row1->type != PLC_CONTACT_EMPTY;

        if (!has0 && !has1) {
            continue;
        }
        if (has0 && has1) {
            PlcSlot *slot = &dst->chain[column];
            uint8_t block = plc_rung_add_block(dst, slot);

            if (block == PLC_NO_BLOCK) {
                return;
            }
            dst->blocks[block].branches[0][0].kind = PLC_SLOT_CONTACT;
            dst->blocks[block].branches[0][0].type = (uint8_t)row0->type;
            dst->blocks[block].branches[0][0].device = (uint8_t)row0->device;
            dst->blocks[block].branches[0][0].address = row0->address;
            dst->blocks[block].branches[1][0].kind = PLC_SLOT_CONTACT;
            dst->blocks[block].branches[1][0].type = (uint8_t)row1->type;
            dst->blocks[block].branches[1][0].device = (uint8_t)row1->device;
            dst->blocks[block].branches[1][0].address = row1->address;
        } else {
            const PlcContactCell *cell = has0 ? row0 : row1;

            dst->chain[column].kind = PLC_SLOT_CONTACT;
            dst->chain[column].type = (uint8_t)cell->type;
            dst->chain[column].device = (uint8_t)cell->device;
            dst->chain[column].address = cell->address;
        }
    }
}

/* ---------- validation ---------- */

static PlcStatus validate_slot(const PlcRung *rung, const PlcSlot *slot,
                               unsigned depth, PlcDiagnostic *diag)
{
    size_t branch;
    size_t column;

    if (slot->kind == PLC_SLOT_EMPTY) {
        return PLC_OK;
    }
    if (slot->kind == PLC_SLOT_BLOCK) {
        if (depth >= PLC_MODEL_BLOCKS ||
            slot->block >= PLC_MODEL_BLOCKS ||
            !rung->blocks[slot->block].used) {
            set_diag(diag, PLC_ERR_OPERAND, 0, "block reference is invalid");
            return PLC_ERR_OPERAND;
        }
        for (branch = 0; branch < PLC_MODEL_BRANCHES; ++branch) {
            for (column = 0; column < PLC_MODEL_CONTACTS; ++column) {
                PlcStatus status = validate_slot(
                    rung, &rung->blocks[slot->block].branches[branch][column],
                    depth + 1u, diag);

                if (status != PLC_OK) {
                    return status;
                }
            }
        }
        return PLC_OK;
    }
    if (slot->address >= device_limit((PlcDevice)slot->device)) {
        set_diag(diag, PLC_ERR_ADDRESS, 0,
                 "contact address is out of range");
        return PLC_ERR_ADDRESS;
    }
    return PLC_OK;
}

PlcStatus plc_project_validate(const PlcProject *project, PlcDiagnostic *diag)
{
    size_t rung;
    size_t column;

    if (project == NULL) {
        set_diag(diag, PLC_ERR_ARGUMENT, 0, "project is null");
        return PLC_ERR_ARGUMENT;
    }
    if (strcmp(project->format, PLC_PROJECT_FORMAT) != 0) {
        set_diag(diag, PLC_ERR_ARGUMENT, 0,
                 "unsupported project format '%s'", project->format);
        return PLC_ERR_ARGUMENT;
    }
    if (project->version != PLC_PROJECT_VERSION) {
        set_diag(diag, PLC_ERR_ARGUMENT, 0,
                 "unsupported project version %u", (unsigned)project->version);
        return PLC_ERR_ARGUMENT;
    }
    if (project->scan_ms < 1u || project->scan_ms > 1000u) {
        set_diag(diag, PLC_ERR_ARGUMENT, 0,
                 "scan period %u ms is out of range",
                 (unsigned)project->scan_ms);
        return PLC_ERR_ARGUMENT;
    }

    for (rung = 0; rung < PLC_MODEL_RUNGS; ++rung) {
        const PlcRung *rung_model = &project->rungs[rung];

        if (rung_model->coil == PLC_COIL_NONE) {
            continue;
        }
        if (rung_model->coil_device == PLC_DEV_X) {
            set_diag(diag, PLC_ERR_ADDRESS, 0,
                     "rung %u coil cannot write an X input", (unsigned)rung);
            return PLC_ERR_ADDRESS;
        }
        if (rung_model->coil == PLC_COIL_TON) {
            if (rung_model->coil_device != PLC_DEV_T) {
                set_diag(diag, PLC_ERR_OPERAND, 0,
                         "TON requires a T timer device");
                return PLC_ERR_OPERAND;
            }
            if (rung_model->coil_time_ms == 0u) {
                set_diag(diag, PLC_ERR_OPERAND, 0,
                         "TON time must be greater than 0");
                return PLC_ERR_OPERAND;
            }
        } else if (rung_model->coil_device == PLC_DEV_T) {
            set_diag(diag, PLC_ERR_OPERAND, 0,
                     "only TON can use a T timer device");
            return PLC_ERR_OPERAND;
        }
        if (rung_model->coil_address >= device_limit(rung_model->coil_device)) {
            set_diag(diag, PLC_ERR_ADDRESS, 0, "coil address is out of range");
            return PLC_ERR_ADDRESS;
        }

        for (column = 0; column < PLC_MODEL_CONTACTS; ++column) {
            PlcStatus status = validate_slot(rung_model,
                                             &rung_model->chain[column], 0u,
                                             diag);

            if (status != PLC_OK) {
                return status;
            }
        }
    }
    return PLC_OK;
}

/* ---------- serialization ---------- */

PlcStatus plc_project_to_json(const PlcProject *project, char *buffer,
                              size_t capacity, PlcDiagnostic *diag)
{
    PlcJsonValue *root;
    PlcJsonValue *rungs;
    int written;
    size_t index;

    if (project == NULL || buffer == NULL || capacity == 0u) {
        set_diag(diag, PLC_ERR_ARGUMENT, 0, "project or buffer is null");
        return PLC_ERR_ARGUMENT;
    }

    root = plc_json_new_object();
    if (root == NULL) {
        set_diag(diag, PLC_ERR_OPERAND, 0, "out of memory");
        return PLC_ERR_OPERAND;
    }

    add_string_field(root, "format", project->format);
    add_number_field(root, "version", (double)project->version);
    add_string_field(root, "dialect", project->dialect);
    add_string_field(root, "name", project->name);
    add_number_field(root, "scan_ms", (double)project->scan_ms);

    rungs = plc_json_new_array();
    if (rungs != NULL) {
        for (index = 0; index < PLC_MODEL_RUNGS; ++index) {
            PlcJsonValue *rung_object = rung_to_json(&project->rungs[index]);

            if (rung_object != NULL) {
                plc_json_array_add(rungs, rung_object);
            }
        }
        plc_json_object_add(root, "rungs", rungs);
    }

    add_number_field(root, "checksum", (double)plc_project_checksum(project));

    written = plc_json_write(root, buffer, capacity);
    plc_json_free(root);
    if (written < 0) {
        set_diag(diag, PLC_ERR_OPERAND, 0,
                 "project JSON does not fit in the buffer");
        return PLC_ERR_OPERAND;
    }
    return PLC_OK;
}

PlcStatus plc_project_from_json(PlcProject *project, const char *text,
                                PlcDiagnostic *diag)
{
    PlcJsonValue *root;
    const PlcJsonValue *rungs;
    const char *string_value;
    double number_value;
    uint32_t stored_checksum;
    uint32_t stored_version;
    PlcStatus status;
    size_t index;
    uint8_t legacy_mode;

    if (project == NULL || text == NULL) {
        set_diag(diag, PLC_ERR_ARGUMENT, 0, "project or text is null");
        return PLC_ERR_ARGUMENT;
    }

    root = plc_json_parse(text, diag);
    if (root == NULL) {
        return diag != NULL ? diag->status : PLC_ERR_SYNTAX;
    }
    if (root->type != PLC_JSON_OBJECT) {
        set_diag(diag, PLC_ERR_OPERAND, 0, "project JSON is not an object");
        plc_json_free(root);
        return PLC_ERR_OPERAND;
    }

    plc_project_init(project);

    string_value = plc_json_get_string(plc_json_object_get(root, "format"));
    if (string_value != NULL) {
        (void)snprintf(project->format, sizeof(project->format), "%s",
                       string_value);
    }
    number_value = plc_json_get_number(plc_json_object_get(root, "version"));
    stored_version = (uint32_t)number_value;
    if (stored_version < PLC_PROJECT_VERSION_LEGACY ||
        stored_version > PLC_PROJECT_VERSION) {
        set_diag(diag, PLC_ERR_ARGUMENT, 0,
                 "unsupported project version %u", (unsigned)stored_version);
        plc_json_free(root);
        return PLC_ERR_ARGUMENT;
    }
    project->version = PLC_PROJECT_VERSION;

    string_value = plc_json_get_string(plc_json_object_get(root, "dialect"));
    if (string_value != NULL) {
        (void)snprintf(project->dialect, sizeof(project->dialect), "%s",
                       string_value);
    }
    string_value = plc_json_get_string(plc_json_object_get(root, "name"));
    if (string_value != NULL) {
        (void)snprintf(project->name, sizeof(project->name), "%s",
                       string_value);
    }
    number_value = plc_json_get_number(plc_json_object_get(root, "scan_ms"));
    project->scan_ms = (uint32_t)number_value;

    rungs = plc_json_object_get(root, "rungs");
    if (rungs != NULL && rungs->type == PLC_JSON_ARRAY) {
        if (plc_json_array_size(rungs) > PLC_MODEL_RUNGS) {
            set_diag(diag, PLC_ERR_OPERAND, 0, "too many rungs in project");
            plc_json_free(root);
            return PLC_ERR_OPERAND;
        }
    } else if (rungs != NULL) {
        set_diag(diag, PLC_ERR_OPERAND, 0, "'rungs' is not an array");
        plc_json_free(root);
        return PLC_ERR_OPERAND;
    }

    if (plc_json_object_get(root, "checksum") == NULL) {
        set_diag(diag, PLC_ERR_LOGIC, 0,
                 "project is missing its 'checksum' field");
        plc_json_free(root);
        return PLC_ERR_LOGIC;
    }

    if (stored_version >= PLC_PROJECT_VERSION) {
        /* Current format: parse straight into the chain/block model. */
        for (index = 0; index < plc_json_array_size(rungs);
             ++index) {
            status = rung_from_json(&project->rungs[index],
                                    plc_json_array_at(rungs, index), diag, 0u);
            if (status != PLC_OK) {
                plc_json_free(root);
                return status;
            }
        }
        stored_checksum = (uint32_t)plc_json_get_number(
            plc_json_object_get(root, "checksum"));
        plc_json_free(root);
        if (stored_checksum !=
            project_checksum_build(project, stored_version, 0)) {
            set_diag(diag, PLC_ERR_LOGIC, 0,
                     "project checksum mismatch (stored %u)",
                     (unsigned)stored_checksum);
            return PLC_ERR_LOGIC;
        }
        return plc_project_validate(project, diag);
    }

    /* Pre-v4: two parallel rows of contacts per rung. */
    {
        LegacyProject *legacy = (LegacyProject *)calloc(1, sizeof(*legacy));
        int legacy_ok = legacy != NULL;

        if (legacy == NULL) {
            set_diag(diag, PLC_ERR_OPERAND, 0, "out of memory");
            plc_json_free(root);
            return PLC_ERR_OPERAND;
        }
        legacy_mode = stored_version >= PLC_PROJECT_VERSION_V3 ? 1u : 0u;
        for (index = 0; legacy_ok && index < plc_json_array_size(rungs);
             ++index) {
            status = legacy_rung_from_json(&legacy->rungs[index],
                                           plc_json_array_at(rungs, index),
                                           diag, 0u, legacy_mode);
            legacy_ok = status == PLC_OK;
        }
        if (!legacy_ok) {
            free(legacy);
            plc_json_free(root);
            return status;
        }
        stored_checksum = (uint32_t)plc_json_get_number(
            plc_json_object_get(root, "checksum"));
        plc_json_free(root);

        /* Version 1 hashed cells it never wrote, so its checksum cannot be
         * reproduced; parsing and validation are its only gate. */
        if (stored_version != PLC_PROJECT_VERSION_LEGACY &&
            stored_checksum !=
                legacy_checksum(project, legacy, stored_version, 0)) {
            set_diag(diag, PLC_ERR_LOGIC, 0,
                     "project checksum mismatch (stored %u)",
                     (unsigned)stored_checksum);
            free(legacy);
            return PLC_ERR_LOGIC;
        }
        for (index = 0; index < PLC_MODEL_RUNGS; ++index) {
            legacy_rung_to_model(&legacy->rungs[index],
                                 &project->rungs[index]);
        }
        free(legacy);
        return plc_project_validate(project, diag);
    }
}
