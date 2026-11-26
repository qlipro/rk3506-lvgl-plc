#ifndef PLC_IO_RMIO_H
#define PLC_IO_RMIO_H

#include "plc_io_map.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Apply the RM_IO crossbar for a saved map.
 *
 * Only PWM assignments need routing: the kernel pinctrl driver exposes a
 * named group for each (RM_IO, PWM channel) pair, and writing
 * "<group> rm_ioN" to pinmux-select is exactly what the PWM page already
 * does for RM_IO1.
 *
 * Plain GPIO needs no routing on this board: the pad still drives from the
 * GPIO controller while the crossbar holds a peripheral function, so the
 * "temporarily steal the pin" behaviour the UI promises works without
 * pre-disabling anything in the device tree.
 *
 * Returns 0 when every PWM assignment was routed, -1 otherwise.
 */
int plc_io_rmio_apply(const PlcIoMap *map);

/*
 * Current function ID on the pin's RM_IO, or -1 when the pin is not routable
 * (or the crossbar cannot be mapped). 0 means plain GPIO.
 */
int plc_io_rmio_pin_func(int pin);

/*
 * 1 when the crossbar holds plain GPIO on this pin's RM_IO, i.e. nothing on
 * the EVB drives the pad. The pin table's `default_func` is only the EVB
 * default and says nothing about the running system, so this is what the
 * mapping page uses to decide whether to show it.
 *
 * Returns 0 both for a pin that is in use and for a pin that cannot be
 * inspected. Nothing here writes to the crossbar.
 */
int plc_io_rmio_pin_is_free(int pin);

#ifdef __cplusplus
}
#endif

#endif
