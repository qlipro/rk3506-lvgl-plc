#ifndef PLC_PROGRAM_H
#define PLC_PROGRAM_H

#include <stddef.h>
#include <stdint.h>

#include "plc.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Ladder project model + JSON serialization.
 *
 * The ladder model is shared with the LVGL editor: the editor edits a
 * PlcProject's rungs directly, and the project layer serializes them to JSON
 * for persistent storage. The model is deliberately free of LVGL.
 *
 * A rung is a series chain of slots. A slot is either empty, a single contact,
 * or a parallel block; a block holds two branch chains, and every slot of a
 * branch chain can again be a block. That makes arbitrary series/parallel
 * nesting representable, e.g. X0 * (X1 + X2*X3).
 */

#define PLC_MODEL_RUNGS 48u
#define PLC_MODEL_BRANCHES 2u
#define PLC_MODEL_CONTACTS 7u

/* Parallel blocks per rung. Each block is one level of nesting, so this also
 * bounds the achievable depth. */
#define PLC_MODEL_BLOCKS 6u
#define PLC_NO_BLOCK 0xFFu

#define PLC_PROJECT_FORMAT "rk3506-plc"
#define PLC_PROJECT_VERSION 4u

/* Older formats, still readable:
 *   1: checksum hashed cells that were never written to disk
 *   2: fixed checksum, but no rung layout selector
 *   3: rung layout selector (legacy / columns) */
#define PLC_PROJECT_VERSION_LEGACY 1u
#define PLC_PROJECT_VERSION_V2 2u
#define PLC_PROJECT_VERSION_V3 3u

#define PLC_PROJECT_NAME_MAX 32u
#define PLC_PROJECT_DIALECT_MAX 16u
#define PLC_PROJECT_FORMAT_MAX 16u

/* Upper bound for a serialized project. Rungs are chained with up to six
 * nested blocks each, so this has to cover a deeply nested ladder. */
#define PLC_PROJECT_JSON_BUFFER_SIZE 65536u

/* Coil / contact element types. The numeric values are part of the stored
 * format and must not change. */
typedef enum {
    PLC_COIL_NONE = 0,
    PLC_COIL_OUT,
    PLC_COIL_SET,
    PLC_COIL_RST,
    PLC_COIL_TON
} PlcCoilType;

typedef enum {
    PLC_CONTACT_EMPTY = 0,
    PLC_CONTACT_NO,
    PLC_CONTACT_NC
} PlcContactType;

typedef struct {
    PlcContactType type;
    PlcDevice device;
    uint16_t address;
} PlcContactCell;

/* One position in a series chain. */
typedef enum {
    PLC_SLOT_EMPTY = 0,
    PLC_SLOT_CONTACT,
    PLC_SLOT_BLOCK
} PlcSlotKind;

typedef struct {
    uint8_t kind;    /* PlcSlotKind */
    uint8_t type;    /* PlcContactType, kind == PLC_SLOT_CONTACT */
    uint8_t device;  /* PlcDevice, kind == PLC_SLOT_CONTACT */
    uint16_t address;/* kind == PLC_SLOT_CONTACT */
    uint8_t block;   /* block index, kind == PLC_SLOT_BLOCK */
} PlcSlot;

/* A parallel block: two branch chains plus the link back to the slot that
 * contains it. `parent == PLC_NO_BLOCK` means the rung chain holds it. */
typedef struct {
    PlcSlot branches[PLC_MODEL_BRANCHES][PLC_MODEL_CONTACTS];
    uint8_t parent;
    uint8_t parent_branch;
    uint8_t used;
} PlcBlock;

typedef struct {
    PlcContactCell contacts[PLC_MODEL_CONTACTS];
} PlcBranch;

typedef struct {
    PlcSlot chain[PLC_MODEL_CONTACTS];
    PlcBlock blocks[PLC_MODEL_BLOCKS];
    uint8_t block_count;
    PlcCoilType coil;
    PlcDevice coil_device;
    uint16_t coil_address;
    uint32_t coil_time_ms;

    /*
     * Editor projection of one view level (row A/B of the 7-column grid).
     * `branches` holds the contact cells, `view_kind` says whether a cell is a
     * nested block, and `view_block` is the block currently opened in this
     * rung (PLC_NO_BLOCK = the rung chain). None of this is persisted or
     * checksummed; it is rebuilt by the editor from chain/blocks.
     */
    PlcBranch branches[PLC_MODEL_BRANCHES];
    uint8_t view_kind[PLC_MODEL_BRANCHES][PLC_MODEL_CONTACTS];
    uint8_t view_block;
} PlcRung;

typedef struct {
    char format[PLC_PROJECT_FORMAT_MAX];
    uint32_t version;
    char dialect[PLC_PROJECT_DIALECT_MAX];
    char name[PLC_PROJECT_NAME_MAX];
    uint32_t scan_ms;
    PlcRung rungs[PLC_MODEL_RUNGS];
} PlcProject;

/* Fill format/version/dialect/scan_ms defaults and clear the rungs. */
void plc_project_init(PlcProject *project);

/* Reset a rung to an empty chain with no coil. */
void plc_rung_clear(PlcRung *rung);

/* Every rung is drawn as two parallel branches, so the model keeps a root
 * block: chain[0] is a block whose branches are the A/B rows. This returns
 * that block, creating it (and moving any plain chain slots into branch A)
 * when the rung does not have one yet. */
uint8_t plc_rung_root_block(PlcRung *rung);

/* Rebuild rung->branches/view_kind from chain/blocks for the given view
 * (PLC_NO_BLOCK shows the rung chain, otherwise that block's two branches). */
void plc_rung_flatten(PlcRung *rung, uint8_t view_block);

/* Write the current view back into chain/blocks. Cells shown as nested blocks
 * are left untouched. */
void plc_rung_commit(PlcRung *rung);

/* Allocate a block inside a rung and link it into the given slot. Returns the
 * block index, or PLC_NO_BLOCK when the rung is out of block space. */
uint8_t plc_rung_add_block(PlcRung *rung, PlcSlot *slot);

/* Release a block and every block nested inside it. */
void plc_rung_free_block(PlcRung *rung, uint8_t block);

/* Convert a slot (and anything nested in it) back to empty. */
void plc_slot_clear(PlcRung *rung, PlcSlot *slot);

/* Validate addresses, coil/device combinations and scan period. */
PlcStatus plc_project_validate(const PlcProject *project,
                               PlcDiagnostic *diag);

/* Content checksum (FNV-1a over the fields that JSON persists). */
uint32_t plc_project_checksum(const PlcProject *project);

/* Serialize to a NUL-terminated JSON buffer, including the checksum field. */
PlcStatus plc_project_to_json(const PlcProject *project, char *buffer,
                              size_t capacity, PlcDiagnostic *diag);

/* Parse JSON, validate and verify the checksum. Older versions are upgraded
 * in place to the current model. */
PlcStatus plc_project_from_json(PlcProject *project, const char *text,
                                PlcDiagnostic *diag);

/* Number of contacts in a rung, ignoring empty slots. */
size_t plc_rung_contact_count(const PlcRung *rung);

/* Contacts in one branch chain of a block. */
size_t plc_block_branch_count(const PlcRung *rung, uint8_t block,
                              size_t branch);

/* A block can be drawn as a simple two-row pair when each branch holds at
 * most one contact and nothing is nested. Returns 1 and fills the cells. */
int plc_block_inline_pair(const PlcRung *rung, uint8_t block,
                          PlcContactCell *row0, PlcContactCell *row1);

/* Compile the project to the relay IL understood by plc_program_parse().
 * Returns PLC_ERR_OPERAND when the output does not fit in `capacity`. */
PlcStatus plc_project_compile(const PlcProject *project, char *source,
                              size_t capacity, PlcDiagnostic *diag);

#ifdef __cplusplus
}
#endif

#endif
