#ifndef SETTING_H
#define SETTING_H

#include "lvgl/lvgl.h"

typedef void (*setting_back_cb_t)(lv_event_t *event);

void setting_init(lv_display_t *display, lv_timer_t *background_timer);
lv_obj_t *setting_create_screen(setting_back_cb_t back_cb);

#endif
