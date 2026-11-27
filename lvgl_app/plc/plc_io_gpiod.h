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

/*
 * Release only the lines whose slot is not marked `hold`, leaving the rest
 * claimed and still driven at whatever level was written last. A held line
 * therefore survives STOP/exit instead of floating back to a level the
 * external circuit may read as "on".
 */
void plc_io_gpiod_release_unheld(PlcIoGpiod *gpio, const PlcIoMap *map);

/* 1 when at least one line is still claimed, i.e. the handle must be kept. */
int plc_io_gpiod_has_held(const PlcIoGpiod *gpio);

/* Driver view valid until plc_io_gpiod_destroy(). */
PlcIoDriver plc_io_gpiod_driver(PlcIoGpiod *gpio);

#ifdef __cplusplus
}
#endif

#endif
