#ifndef PLC_IO_GPIOD_H
#define PLC_IO_GPIOD_H

#include "plc_io_hw.h"
#include "plc_io_map.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * libgpiod-backed implementation of PlcIoDriver.
 *
 * This is the only file that talks to /dev/gpiochipN. It is built for the ARM
 * target only; the host tests use a fake driver instead. The map decides which
 * lines to claim: X slots become inputs, Y slots become outputs driven low.
 */

typedef struct PlcIoGpiod PlcIoGpiod;

/* Claim every GPIO line the map assigns. Returns NULL if a chip or line
 * cannot be opened/claimed. */
PlcIoGpiod *plc_io_gpiod_create(const PlcIoMap *map);
void plc_io_gpiod_destroy(PlcIoGpiod *gpio);

/* Driver view valid until plc_io_gpiod_destroy(). */
PlcIoDriver plc_io_gpiod_driver(PlcIoGpiod *gpio);

#ifdef __cplusplus
}
#endif

#endif
