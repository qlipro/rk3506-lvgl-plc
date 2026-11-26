#ifndef MY_PWM_H
#define MY_PWM_H

#include "lvgl/lvgl.h"

// 返回键的回调（让外部传进来，方便跳回主页）
typedef void (*pwm_back_cb_t)(void);

// 创建 PWM 页面，并传入返回主页的回调
void create_pwm_screen(lv_obj_t * parent_scr, pwm_back_cb_t back_cb);

// 初始化 PWM 底层硬件
void init_pwm_hardware(void);

/*
 * PLC 侧（Y4）对 PWM 输出的所有权接口。
 *
 * Y4 的物理含义就是 PWM0_CH1 的使能，所以 PLC 不再单独驱动一根 GPIO：
 * 它只切 enable，pinmux 保持原样，绝不把 pin1 抢到 SPI0_CLK。
 */
uint8_t pwm_output_get(void);
int pwm_output_set(int on);

/* RUN 期间锁住 PWM 页的使能开关，避免界面和梯形图同时写同一个位。 */
void pwm_ui_set_locked(int locked);

#endif // MY_PWM_H