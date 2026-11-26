#ifndef PLC_IO_UI_H
#define PLC_IO_UI_H

#include "lvgl/lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*plc_io_back_cb_t)(void);

/*
 * Build the X/Y pin assignment screen.
 *
 * The page edits a PlcIoMap in memory: each X/Y slot gets a pin dropdown, an
 * RM_IO pin additionally gets a function dropdown, and every slot has an
 * invert switch. SAVE writes the map to <dir>/io_map.json, LOAD reads it back.
 * `back_cb` is called by the back button.
 */
lv_obj_t *plc_io_create_screen(plc_io_back_cb_t back_cb);

#ifdef __cplusplus
}
#endif

#endif
