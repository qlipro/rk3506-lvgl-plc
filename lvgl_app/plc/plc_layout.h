#ifndef PLC_LAYOUT_H
#define PLC_LAYOUT_H

#include <stddef.h>
#include <stdint.h>

#include "plc_program.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Ladder geometry for one rung.
 *
 * A rung is a series chain of slots; a parallel block stacks its branches in
 * consecutive rows, and its first branch shares the row of the chain that
 * contains it. That is the usual ladder convention: the through line runs on
 * top and parallel branches hang below it.
 *
 * The layout is a grid of rows x columns. Every contact occupies one cell; a
 * chain draws a horizontal wire along its row; a block adds a vertical wire
 * at each end spanning its rows, which is what makes a branch visually start
 * and end at its own columns.
 */

#define PLC_LAYOUT_MAX_ROWS 8
#define PLC_LAYOUT_MAX_COLS PLC_MODEL_CONTACTS
#define PLC_LAYOUT_MAX_CELLS 64
#define PLC_LAYOUT_MAX_WIRES 64

typedef struct {
    uint8_t row;
    uint8_t col;
    PlcContactCell cell;
    uint8_t block; /* owning block, PLC_NO_BLOCK when on the rung chain */
    uint8_t branch;
    uint8_t slot;  /* index inside that chain */
} PlcLayoutCell;

typedef struct {
    uint8_t row;
    uint8_t col;
    uint8_t length; /* in columns */
} PlcLayoutHWire;

typedef struct {
    uint8_t col;
    uint8_t row;
    uint8_t length; /* in rows */
} PlcLayoutVWire;

/* Geometry of one parallel block. The renderer uses this to place an empty
 * branch's insertion point and to find a block's right edge without walking
 * the tree again. */
typedef struct {
    uint8_t block;
    uint8_t row;   /* top row of the block */
    uint8_t col;   /* left column of the block */
    uint8_t width; /* in columns */
    uint8_t height;/* in rows */
    uint8_t branch_row[2];   /* first row of each branch */
    uint8_t branch_width[2]; /* width of each branch in columns */
} PlcLayoutBlock;

typedef struct {
    uint8_t rows;
    uint8_t cols;
    uint8_t cell_count;
    uint8_t hwire_count;
    uint8_t vwire_count;
    uint8_t block_count;
    uint8_t overflow; /* 1 when the rung does not fit the grid */
    PlcLayoutCell cells[PLC_LAYOUT_MAX_CELLS];
    PlcLayoutHWire hwires[PLC_LAYOUT_MAX_WIRES];
    PlcLayoutVWire vwires[PLC_LAYOUT_MAX_WIRES];
    PlcLayoutBlock blocks[PLC_MODEL_BLOCKS];
} PlcLayout;

/* Compute the layout of one rung. Returns the number of rows used, or 0 when
 * the rung is empty. `layout->overflow` is set when the rung exceeds the grid
 * limits; the layout is then clipped but still usable for drawing. */
uint8_t plc_layout_rung(const PlcRung *rung, PlcLayout *layout);

#ifdef __cplusplus
}
#endif

#endif
