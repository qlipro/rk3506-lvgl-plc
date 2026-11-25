#include "plc_layout.h"

#include <string.h>

/* Lay out one chain starting at (row, col). Returns the chain height in rows
 * and stores its width in *width_out. */
static uint8_t layout_chain(const PlcRung *rung, const PlcSlot *slots, int count,
                            uint8_t row, uint8_t col, uint8_t block,
                            uint8_t branch, PlcLayout *out, uint8_t *width_out,
                            unsigned depth);

static void add_cell(PlcLayout *out, uint8_t row, uint8_t col,
                     const PlcSlot *slot, uint8_t block, uint8_t branch,
                     uint8_t index)
{
    PlcLayoutCell *cell;

    if (row >= PLC_LAYOUT_MAX_ROWS || col >= PLC_LAYOUT_MAX_COLS) {
        out->overflow = 1;
        return;
    }
    if (out->cell_count >= PLC_LAYOUT_MAX_CELLS) {
        out->overflow = 1;
        return;
    }
    cell = &out->cells[out->cell_count++];
    cell->row = row;
    cell->col = col;
    cell->cell.type = (PlcContactType)slot->type;
    cell->cell.device = (PlcDevice)slot->device;
    cell->cell.address = slot->address;
    cell->block = block;
    cell->branch = branch;
    cell->slot = index;
}

static void add_hwire(PlcLayout *out, uint8_t row, uint8_t col, uint8_t length)
{
    PlcLayoutHWire *wire;

    if (length == 0u) {
        return;
    }
    if (out->hwire_count >= PLC_LAYOUT_MAX_WIRES) {
        out->overflow = 1;
        return;
    }
    wire = &out->hwires[out->hwire_count++];
    wire->row = row;
    wire->col = col;
    wire->length = length;
}

static void add_vwire(PlcLayout *out, uint8_t col, uint8_t row, uint8_t length)
{
    PlcLayoutVWire *wire;

    if (length < 2u) {
        return; /* a single row needs no vertical connector */
    }
    if (out->vwire_count >= PLC_LAYOUT_MAX_WIRES) {
        out->overflow = 1;
        return;
    }
    wire = &out->vwires[out->vwire_count++];
    wire->col = col;
    wire->row = row;
    wire->length = length;
}

/* Lay out a block at (row, col). Returns its height; width in *width_out. */
static uint8_t layout_block(const PlcRung *rung, uint8_t block_index,
                            uint8_t row, uint8_t col, PlcLayout *out,
                            uint8_t *width_out, unsigned depth)
{
    uint8_t height = 0;
    uint8_t width = 0;
    uint8_t record = PLC_NO_BLOCK;
    size_t branch;

    if (depth > PLC_MODEL_BLOCKS || block_index >= PLC_MODEL_BLOCKS ||
        !rung->blocks[block_index].used) {
        out->overflow = 1;
        *width_out = 0;
        return 0;
    }

    if (out->block_count < PLC_MODEL_BLOCKS) {
        record = out->block_count++;
        out->blocks[record].block = block_index;
        out->blocks[record].row = row;
        out->blocks[record].col = col;
    } else {
        out->overflow = 1;
    }

    for (branch = 0; branch < PLC_MODEL_BRANCHES; ++branch) {
        uint8_t branch_width = 0;
        uint8_t branch_height;

        if (record < PLC_MODEL_BLOCKS) {
            out->blocks[record].branch_row[branch] = (uint8_t)(row + height);
        }
        branch_height = layout_chain(
            rung, rung->blocks[block_index].branches[branch],
            (int)PLC_MODEL_CONTACTS, (uint8_t)(row + height), col,
            block_index, (uint8_t)branch, out, &branch_width, depth + 1u);
        /* An empty branch still occupies a row so the block keeps its shape
         * once the user starts drawing in it. */
        if (branch_height == 0u) {
            branch_height = 1u;
        }
        if (record < PLC_MODEL_BLOCKS) {
            out->blocks[record].branch_width[branch] = branch_width;
        }
        height = (uint8_t)(height + branch_height);
        if (branch_width > width) {
            width = branch_width;
        }
    }

    /* Vertical connectors at both ends of the block make the branch start and
     * end at its own columns. */
    if (width > 0u) {
        add_vwire(out, col, row, height);
        add_vwire(out, (uint8_t)(col + width), row, height);
    }

    if (record < PLC_MODEL_BLOCKS) {
        out->blocks[record].width = width;
        out->blocks[record].height = height;
    }
    *width_out = width;
    return height;
}

static uint8_t layout_chain(const PlcRung *rung, const PlcSlot *slots, int count,
                            uint8_t row, uint8_t col, uint8_t block,
                            uint8_t branch, PlcLayout *out, uint8_t *width_out,
                            unsigned depth)
{
    int index;
    uint8_t cursor = col;
    uint8_t height = 0;
    int any = 0;

    for (index = 0; index < count; ++index) {
        const PlcSlot *slot = &slots[index];
        uint8_t slot_height;
        uint8_t slot_width;

        if (slot->kind == PLC_SLOT_EMPTY) {
            continue;
        }
        any = 1;
        if (slot->kind == PLC_SLOT_BLOCK) {
            slot_height = layout_block(rung, slot->block, row,
                                       (uint8_t)(cursor),
                                       out, &slot_width, depth);
        } else {
            add_cell(out, row, cursor, slot, block, branch, (uint8_t)index);
            slot_width = 1;
            slot_height = 1;
        }
        cursor = (uint8_t)(cursor + slot_width);
        if (slot_height > height) {
            height = slot_height;
        }
    }

    if (any) {
        add_hwire(out, row, col, (uint8_t)(cursor - col));
        if (height == 0u) {
            height = 1u;
        }
    }
    *width_out = (uint8_t)(cursor - col);
    return height;
}

uint8_t plc_layout_rung(const PlcRung *rung, PlcLayout *layout)
{
    uint8_t width = 0;
    uint8_t height;

    if (rung == NULL || layout == NULL) {
        return 0;
    }
    memset(layout, 0, sizeof(*layout));

    height = layout_chain(rung, rung->chain, (int)PLC_MODEL_CONTACTS, 0u, 0u,
                          PLC_NO_BLOCK, 0u, layout, &width, 0u);

    layout->rows = height;
    layout->cols = width;
    if (height > PLC_LAYOUT_MAX_ROWS || width > PLC_LAYOUT_MAX_COLS) {
        layout->overflow = 1;
    }
    return height;
}
