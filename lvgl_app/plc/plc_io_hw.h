#ifndef PLC_IO_HW_H
#define PLC_IO_HW_H

#include <stddef.h>
#include <stdint.h>

#include "plc.h"
#include "plc_io_map.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Platform-neutral GPIO glue between the PlcIoMap and the scan image.
 *
 * The driver is the only hardware-specific part: read_line/write_line address
 * a pin by (chip, line). Everything in this file is pure logic, so the mapping
 * rules can be tested on the host with a fake driver; only the libgpiod
 * implementation in plc_io_gpiod.c touches real hardware.
 *
 * Only slots whose assignment is actually a GPIO function are driven. A routed
 * pin configured as a PWM channel is left to the PWM owner (Y4), so the two
 * paths never write the same pin.
 */

typedef struct {
    void *ctx;
    /* Return 0 on success, -1 on error. `value` is 0 or 1. */
    int (*read_line)(void *ctx, int chip, int line, int *value);
    int (*write_line)(void *ctx, int chip, int line, int value);
} PlcIoDriver;

/*
 * Refresh x_image from the mapped X pins. `x_count` is the number of X
 * entries in the image (normally PLC_X_COUNT). Unassigned slots are left
 * untouched so the caller keeps whatever default it wants.
 */
int plc_io_hw_read_inputs(const PlcIoMap *map, const PlcIoDriver *driver,
                          uint8_t *x_image, size_t x_count);

/* Drive the mapped Y pins from y_image, applying per-slot invert. */
int plc_io_hw_write_outputs(const PlcIoMap *map, const PlcIoDriver *driver,
                            const uint8_t *y_image, size_t y_count);

/*
 * Force every mapped GPIO output physically low, regardless of invert. This
 * is the STOP/FAULT/shutdown path: the electrical pin, not the logical bit,
 * is what must be safe.
 */
int plc_io_hw_safe_off(const PlcIoMap *map, const PlcIoDriver *driver);

#ifdef __cplusplus
}
#endif

#endif
