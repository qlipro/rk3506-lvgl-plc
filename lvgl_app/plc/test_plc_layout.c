/* Ladder geometry tests: the tree must turn into the rows/columns a real
 * ladder drawing expects. */
#include "plc_layout.h"

#include <stdio.h>
#include <string.h>

static int g_failures;

#define CHECK(expr)                                                          \
    do {                                                                     \
        if (!(expr)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
            ++g_failures;                                                    \
        }                                                                    \
    } while (0)

static void set_chain(PlcRung *rung, size_t column, PlcDevice device,
                      uint16_t address)
{
    PlcSlot *slot = &rung->chain[column];

    slot->kind = PLC_SLOT_CONTACT;
    slot->type = PLC_CONTACT_NO;
    slot->device = (uint8_t)device;
    slot->address = address;
}

static void set_branch(PlcRung *rung, uint8_t block, size_t branch,
                       size_t position, PlcDevice device, uint16_t address)
{
    PlcSlot *slot = &rung->blocks[block].branches[branch][position];

    slot->kind = PLC_SLOT_CONTACT;
    slot->type = PLC_CONTACT_NO;
    slot->device = (uint8_t)device;
    slot->address = address;
}

static const PlcLayoutCell *cell_at(const PlcLayout *layout, int row, int col)
{
    int i;

    for (i = 0; i < (int)layout->cell_count; ++i) {
        if (layout->cells[i].row == row && layout->cells[i].col == col) {
            return &layout->cells[i];
        }
    }
    return NULL;
}

static const PlcLayoutBlock *block_at(const PlcLayout *layout, uint8_t block)
{
    int i;

    for (i = 0; i < (int)layout->block_count; ++i) {
        if (layout->blocks[i].block == block) {
            return &layout->blocks[i];
        }
    }
    return NULL;
}

static int has_vwire(const PlcLayout *layout, int col, int row, int length)
{
    int i;

    for (i = 0; i < (int)layout->vwire_count; ++i) {
        if (layout->vwires[i].col == col && layout->vwires[i].row == row &&
            layout->vwires[i].length == length) {
            return 1;
        }
    }
    return 0;
}

static int has_hwire(const PlcLayout *layout, int row, int col, int length)
{
    int i;

    for (i = 0; i < (int)layout->hwire_count; ++i) {
        if (layout->hwires[i].row == row && layout->hwires[i].col == col &&
            layout->hwires[i].length == length) {
            return 1;
        }
    }
    return 0;
}

/* (X0*X1) + (X2*X3): two rows, two columns, rails at both ends. */
static void test_two_series_branches(void)
{
    PlcRung rung;
    PlcLayout layout;
    uint8_t block;

    memset(&rung, 0, sizeof(rung));
    rung.view_block = PLC_NO_BLOCK;
    block = plc_rung_add_block(&rung, &rung.chain[0]);
    CHECK(block != PLC_NO_BLOCK);
    set_branch(&rung, block, 0, 0, PLC_DEV_X, 0);
    set_branch(&rung, block, 0, 1, PLC_DEV_X, 1);
    set_branch(&rung, block, 1, 0, PLC_DEV_X, 2);
    set_branch(&rung, block, 1, 1, PLC_DEV_X, 3);
    rung.coil = PLC_COIL_OUT;
    rung.coil_device = PLC_DEV_Y;

    CHECK(plc_layout_rung(&rung, &layout) == 2u);
    CHECK(layout.rows == 2u);
    CHECK(layout.cols == 2u);
    CHECK(layout.overflow == 0u);
    CHECK(layout.cell_count == 4u);

    CHECK(cell_at(&layout, 0, 0) != NULL);
    CHECK(cell_at(&layout, 0, 1) != NULL);
    CHECK(cell_at(&layout, 1, 0) != NULL);
    CHECK(cell_at(&layout, 1, 1) != NULL);
    CHECK(cell_at(&layout, 1, 0)->cell.address == 2u);
    CHECK(cell_at(&layout, 1, 1)->cell.address == 3u);

    /* The root block's geometry is exposed for the renderer. */
    CHECK(layout.block_count == 1u);
    CHECK(block_at(&layout, block) != NULL);
    CHECK(block_at(&layout, block)->row == 0u);
    CHECK(block_at(&layout, block)->col == 0u);
    CHECK(block_at(&layout, block)->width == 2u);
    CHECK(block_at(&layout, block)->height == 2u);
    CHECK(block_at(&layout, block)->branch_row[0] == 0u);
    CHECK(block_at(&layout, block)->branch_row[1] == 1u);
    CHECK(block_at(&layout, block)->branch_width[0] == 2u);
    CHECK(block_at(&layout, block)->branch_width[1] == 2u);

    /* Both rows are wires; the block has a rail at each end. */
    CHECK(has_hwire(&layout, 0, 0, 2));
    CHECK(has_hwire(&layout, 1, 0, 2));
    CHECK(has_vwire(&layout, 0, 0, 2));
    CHECK(has_vwire(&layout, 2, 0, 2));
}

/* A * (B + C) * D: the group sits in the middle of the series chain, its
 * second branch hangs below, and the chain continues on the top row. */
static void test_group_inside_chain(void)
{
    PlcRung rung;
    PlcLayout layout;
    uint8_t block;

    memset(&rung, 0, sizeof(rung));
    rung.view_block = PLC_NO_BLOCK;
    set_chain(&rung, 0, PLC_DEV_X, 0);
    block = plc_rung_add_block(&rung, &rung.chain[1]);
    CHECK(block != PLC_NO_BLOCK);
    set_branch(&rung, block, 0, 0, PLC_DEV_X, 1);
    set_branch(&rung, block, 1, 0, PLC_DEV_X, 2);
    set_chain(&rung, 2, PLC_DEV_X, 3);

    CHECK(plc_layout_rung(&rung, &layout) == 2u);
    CHECK(layout.cols == 3u);

    /* A at column 0, B at column 1 on the top row, D at column 2. */
    CHECK(cell_at(&layout, 0, 0) != NULL);
    CHECK(cell_at(&layout, 0, 1) != NULL);
    CHECK(cell_at(&layout, 0, 2) != NULL);
    CHECK(cell_at(&layout, 0, 2)->cell.address == 3u);
    /* C hangs below B. */
    CHECK(cell_at(&layout, 1, 1) != NULL);
    CHECK(cell_at(&layout, 1, 1)->cell.address == 2u);
    CHECK(cell_at(&layout, 1, 0) == NULL);

    /* Rails at the group's own columns. */
    CHECK(has_vwire(&layout, 1, 0, 2));
    CHECK(has_vwire(&layout, 2, 0, 2));
}

/* Three levels: X0 * (X1 + (X2 + X3)) uses three rows. */
static void test_deep_layout(void)
{
    PlcRung rung;
    PlcLayout layout;
    uint8_t outer;
    uint8_t inner;

    memset(&rung, 0, sizeof(rung));
    rung.view_block = PLC_NO_BLOCK;
    set_chain(&rung, 0, PLC_DEV_X, 0);
    outer = plc_rung_add_block(&rung, &rung.chain[1]);
    set_branch(&rung, outer, 0, 0, PLC_DEV_X, 1);
    inner = plc_rung_add_block(&rung, &rung.blocks[outer].branches[1][0]);
    set_branch(&rung, inner, 0, 0, PLC_DEV_X, 2);
    set_branch(&rung, inner, 1, 0, PLC_DEV_X, 3);

    CHECK(plc_layout_rung(&rung, &layout) == 3u);
    CHECK(layout.rows == 3u);
    CHECK(cell_at(&layout, 0, 0) != NULL); /* X0 */
    CHECK(cell_at(&layout, 0, 1) != NULL); /* X1 */
    CHECK(cell_at(&layout, 1, 1) != NULL); /* X2 */
    CHECK(cell_at(&layout, 2, 1) != NULL); /* X3 */
}

static void test_empty_rung(void)
{
    PlcRung rung;
    PlcLayout layout;

    memset(&rung, 0, sizeof(rung));
    rung.view_block = PLC_NO_BLOCK;
    CHECK(plc_layout_rung(&rung, &layout) == 0u);
    CHECK(layout.cell_count == 0u);
    CHECK(layout.rows == 0u);
}

int main(void)
{
    test_two_series_branches();
    test_group_inside_chain();
    test_deep_layout();
    test_empty_rung();

    if (g_failures != 0) {
        fprintf(stderr, "%d layout test(s) failed\n", g_failures);
        return 1;
    }
    printf("all layout tests passed\n");
    return 0;
}
