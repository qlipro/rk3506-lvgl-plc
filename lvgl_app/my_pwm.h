#ifndef MY_PWM_H
#define MY_PWM_H

#include "lvgl/lvgl.h"

// 返回键的回调（让外部传进来，方便跳回主页）
typedef void (*pwm_back_cb_t)(void);

// 创建 PWM 页面，并传入返回主页的回调
void create_pwm_screen(lv_obj_t * parent_scr, pwm_back_cb_t back_cb);

// 初始化 PWM 底层硬件
void init_pwm_hardware(void);

#endif // MY_PWM_H