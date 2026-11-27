#ifndef PLC_IO_MAP_H
#define PLC_IO_MAP_H

#include <stddef.h>
#include <stdint.h>

#include "plc.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * X/Y to physical pin mapping.
 *
 * Nothing is pre-assigned: every slot starts empty and the user picks a pin
 * from the settings page. All pins are routed through RK3506's IO matrix
 * (RM_IO), so one pin can carry a chosen function (plain GPIO, or a PWM
 * channel). Selecting a function is what the RM_IO router register holds,
 * which is the same mechanism the PWM page already uses for RM_IO1.
 *
 * The old "fixed GPIO" header pins turned out to be muxed to DSMC on this
 * board and cannot drive the pad, so they are no longer in the catalogue.
 *
 * Adding a PWM channel after the device tree is extended is a one-row change
 * to the function table: give it its RM_IO number and name. Nothing else in
 * this module, the scanner or the UI knows channel names.
 */

#define PLC_IO_X_SLOTS 4u /* X0 .. X3 */
#define PLC_IO_Y_SLOTS 5u /* Y0 .. Y4 */
#define PLC_IO_SLOT_COUNT (PLC_IO_X_SLOTS + PLC_IO_Y_SLOTS)

#define PLC_IO_FORMAT "rk3506-plc-io"
#define PLC_IO_VERSION 1u
#define PLC_IO_JSON_BUFFER_SIZE 4096u
#define PLC_IO_NAME_MAX 24u

/* Slot index; the X/Y address is derived from it, not stored twice. */
typedef enum {
    PLC_IO_SLOT_X0 = 0,
    PLC_IO_SLOT_X1,
    PLC_IO_SLOT_X2,
    PLC_IO_SLOT_X3,
    PLC_IO_SLOT_Y0,
    PLC_IO_SLOT_Y1,
    PLC_IO_SLOT_Y2,
    PLC_IO_SLOT_Y3,
    PLC_IO_SLOT_Y4
} PlcIoSlot;

typedef enum {
    PLC_IO_KIND_NONE = 0, /* slot unused */
    PLC_IO_KIND_FIXED,    /* plain GPIO pin, function is always GPIO */
    PLC_IO_KIND_RM_IO     /* routed pin, function comes from the table */
} PlcIoKind;

/* One physical pin. `jp4_pin` is 0 for pins that are not on the expansion
 * header; they stay in the table so a later board revision can expose them
 * without touching the model. */
typedef struct {
    const char *name;         /* "GPIO0_A7", "RM_IO1" */
    const char *default_func; /* default mux on this EVB, e.g. "UART1_TX" */
    uint8_t is_rm_io;
    uint8_t rm_io;      /* RM_IO index, meaningful when is_rm_io */
    uint16_t chip;      /* libgpiod chip number */
    uint16_t line;      /* line offset inside that chip */
    uint8_t jp4_pin;    /* expansion header pin, 0 = not exposed */
    uint8_t on_header;  /* 1 when jp4_pin is wired out */
} PlcIoPinDef;

/* One routable function. `rm_io` is the only RM_IO that can carry it;
 * PLC_IO_RM_IO_ANY means any. */
#define PLC_IO_RM_IO_ANY 0xFFu

typedef struct {
    const char *name;      /* "GPIO", "PWM0_CH1" */
    uint8_t function_id;   /* value written to the RM_IO router */
    uint8_t rm_io;         /* required RM_IO, or PLC_IO_RM_IO_ANY */
    uint8_t is_output;     /* 1 when the function drives the pin */
} PlcIoFunctionDef;

/* RM_IO function ID for plain GPIO: the router passes the pin straight
 * through to the GPIO controller. */
#define PLC_IO_FUNC_ID_GPIO 0u

typedef struct {
    PlcIoKind kind;
    int16_t pin;       /* index into the pin table, -1 when kind is NONE */
    int16_t func;      /* index into the function table, -1 for fixed GPIO */
    uint8_t invert;    /* 1 mirrors the electrical level */
    /* Keep the line claimed after STOP/exit, held at its safe level. Without
     * this the pin is released and floats, which an inverted output reads as
     * "on" for as long as the external pull-up wins. */
    uint8_t hold;
} PlcIoAssignment;

typedef struct {
    uint8_t version;
    PlcIoAssignment slots[PLC_IO_SLOT_COUNT];
} PlcIoMap;

/* Every slot empty. */
void plc_io_map_init(PlcIoMap *map);

/* Catalogues. The returned pointers are static and never freed. */
int plc_io_pin_count(void);
const PlcIoPinDef *plc_io_pin_at(int index);
int plc_io_function_count(void);
const PlcIoFunctionDef *plc_io_function_at(int index);

int plc_io_pin_index_by_name(const char *name);
int plc_io_function_index_by_name(const char *name);

const char *plc_io_slot_name(PlcIoSlot slot);

/* Kept for compatibility; always returns 0 now that every slot takes RM_IO. */
int plc_io_slot_is_fixed_only(PlcIoSlot slot);

/* Address of a slot inside its own device space (X3 -> 3, Y2 -> 2). */
uint16_t plc_io_slot_address(PlcIoSlot slot);
PlcDevice plc_io_slot_device(PlcIoSlot slot);

/* Slot index for an X/Y address, or -1 when the address has no slot. */
int plc_io_slot_for_device(PlcDevice device, uint16_t address);

/*
 * Fill `out` with the indices of the functions that `pin` can carry in
 * `slot`. Returns how many were written; at most max.
 */
int plc_io_legal_functions(PlcIoSlot slot, int pin, int *out, int max);

/* Assign a pin and (for RM_IO) a function. Rejects combinations the slot or
 * the pin cannot represent, and pins already used by another slot. */
PlcStatus plc_io_map_set(PlcIoMap *map, PlcIoSlot slot, int pin, int func,
                         PlcDiagnostic *diag);

/* Clear one slot. */
void plc_io_map_clear(PlcIoMap *map, PlcIoSlot slot);

/* Slot currently owning `pin`, or -1. */
int plc_io_map_owner_of_pin(const PlcIoMap *map, int pin);

/* Reject duplicate pins and impossible slot/pin/function combinations. */
PlcStatus plc_io_map_validate(const PlcIoMap *map, PlcDiagnostic *diag);

PlcStatus plc_io_map_to_json(const PlcIoMap *map, char *buffer,
                             size_t capacity, PlcDiagnostic *diag);
PlcStatus plc_io_map_from_json(PlcIoMap *map, const char *text,
                               PlcDiagnostic *diag);

#ifdef __cplusplus
}
#endif

#endif
