#ifndef PLC_UI_H
#define PLC_UI_H

#include "lvgl/lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*plc_ui_back_cb_t)(void);

void create_plc_screen(lv_obj_t *parent, plc_ui_back_cb_t back_cb);
void plc_ui_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif
