#ifndef MY_SERIAL_H
#define MY_SERIAL_H

#include "lvgl/lvgl.h"

// 返回键回调（由 main.c 传入，用于跳回主页）
typedef void (*serial_back_cb_t)(void);

// 打开串口并启动接收线程；返回 0 成功，-1 失败
int init_serial_hardware(void);

// 停止接收线程并关闭串口
void deinit_serial_hardware(void);

// 创建串口助手页面
void create_serial_screen(lv_obj_t * parent_scr, serial_back_cb_t back_cb);

// 调试用：直接切到某个页签（0=Terminal 1=Config 2=Modbus）
void serial_select_panel(int idx);

#endif // MY_SERIAL_H
