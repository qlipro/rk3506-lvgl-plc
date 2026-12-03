#ifndef DUEL_UI_H
#define DUEL_UI_H

#include "lvgl/lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 创建对决页面（parent 为独立 screen）。back_cb 返回主页。 */
void duel_ui_create(lv_obj_t *parent, void (*back_cb)(void));
/* 离开页面时停引擎，释放线程 */
void duel_ui_shutdown(void);
/* 进入页面时调用：若引擎未在跑则重新开始（支持离开后再进入） */
void duel_ui_resume(void);

#ifdef __cplusplus
}
#endif
#endif
