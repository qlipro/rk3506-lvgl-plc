#include <stdio.h>
#include <unistd.h>
#include <string.h>
#include <signal.h>
#include <pthread.h>
#include <sched.h>
#include <time.h>
#include "lvgl/lvgl.h"
#include "lv_port_disp.h"
#include "lv_port_indev.h"
#include <stdlib.h>
#include <fcntl.h>
#include <sys/stat.h>
#include "my_pwm.h" 
#include "setting.h"
#include "my_serial.h"
#include "plc_ui.h"
#include "duel/duel_ui.h"
#include "plc_io_ui.h"

static int quit = 0;
static void sig_handler(int sig) { quit = 1; }
static lv_timer_t *sysinfo_timer;

/* 声明两个屏幕对象 */
lv_obj_t * screen_home;
lv_obj_t * screen_settings;
lv_obj_t * screen_func;
lv_obj_t * screen_serial;
lv_obj_t * screen_sysinfo;
lv_obj_t * screen_plc;
lv_obj_t * screen_plc_io;
lv_obj_t * screen_duel;
lv_obj_t * sysinfo_label;

/* ==========================================
 * 事件回调函数
 * ========================================== */
static void my_cb(lv_event_t *e)
{
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    switch (idx) {
        case 0: lv_scr_load(screen_settings); break;
        case 1: lv_scr_load(screen_func);     break;
        case 2: lv_scr_load(screen_serial);   break;
        case 3: lv_scr_load(screen_sysinfo);  break;
        case 4: lv_scr_load(screen_plc);      break;
        case 5: lv_scr_load(screen_plc_io);   break;
        case 6: duel_ui_resume(); lv_scr_load(screen_duel); break;
        default: break;
    }
}


// 点击“返回主页”按钮
static void go_to_home_cb(lv_event_t * e) {
    lv_scr_load(screen_home);
}

/* 无参版本，给 my_serial / setting 这类模块当回调 */
static void go_to_home_void_cb(void) {
    lv_scr_load(screen_home);
}


static void update_sysinfo_timer(lv_timer_t * timer) {
    if (!sysinfo_label) return;

    char buf[256];
    long total_mem = 0, free_mem = 0;
    int cpu_temp = 0;

    // 读取内存
    FILE *fp = fopen("/proc/meminfo", "r");
    if (fp) {
        char line[128];
        while (fgets(line, sizeof(line), fp)) {
            if (strncmp(line, "MemTotal:", 9) == 0) sscanf(line, "MemTotal: %ld kB", &total_mem);
            if (strncmp(line, "MemAvailable:", 13) == 0) sscanf(line, "MemAvailable: %ld kB", &free_mem);
        }
        fclose(fp);
    }

    // 读取温度
    fp = fopen("/sys/class/thermal/thermal_zone0/temp", "r");
    if (fp) {
        fscanf(fp, "%d", &cpu_temp);
        fclose(fp);
    }

    snprintf(buf, sizeof(buf), 
             "System Info:\n\n"
             "CPU Temp: %d.%d °C\n"
             "Total Memory:   %ld MB\n"
             "Free Memory: %ld MB", 
             cpu_temp / 1000, (cpu_temp % 1000) / 100, 
             total_mem / 1024, free_mem / 1024);

    lv_label_set_text(sysinfo_label, buf);
}




/* ==========================================
 * 创建主页 (Home)
 * ========================================== */
void create_home_screen(void) {
    // 1. 创建新屏幕
    screen_home = lv_obj_create(NULL);
    // 设置背景颜色为深灰色
    lv_obj_set_style_bg_color(screen_home, lv_color_hex(0x202020), 0);

    // 2. 添加标题
    lv_obj_t * title = lv_label_create(screen_home);
    lv_label_set_text(title, "Home");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_32, 0);
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 50);

    // 按钮区容器
    lv_obj_t *btn_box = lv_obj_create(screen_home);
    lv_obj_set_size(btn_box, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_align(btn_box, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_opa(btn_box, LV_OPA_TRANSP, 0);   // 透明背景
    lv_obj_set_style_border_width(btn_box, 0, 0);
    lv_obj_set_style_pad_all(btn_box, 0, 0);

    lv_obj_set_flex_flow(btn_box, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(btn_box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_gap(btn_box, 20, 0);


    const char *names[] = {"setting", "function", "serial", "sysinfo", "plc", "plc io", "duel"};
    lv_obj_t *btns[7];

    for (int i = 0; i < 7; i++) {
        btns[i] = lv_btn_create(btn_box);
        lv_obj_set_size(btns[i], 120, 60);

        lv_obj_t *label = lv_label_create(btns[i]);
        lv_label_set_text(label, names[i]);
        lv_obj_center(label);

        lv_obj_add_event_cb(btns[i], my_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }

}

void create_func_screen(void) {
    // 1. 创建屏幕对象
    screen_func = lv_obj_create(NULL);
    
    // 2. 直接调用我们写好的 PWM 模块来绘制界面
    // 并把“返回主页”的函数传进去作为回调
    create_pwm_screen(screen_func, (pwm_back_cb_t)go_to_home_cb);
}

void create_serial_screen_obj(void) {
    screen_serial = lv_obj_create(NULL);
    create_serial_screen(screen_serial, go_to_home_void_cb);
}

void create_duel_screen_obj(void) {
    screen_duel = lv_obj_create(NULL);
    duel_ui_create(screen_duel, go_to_home_void_cb);
}

void create_plc_screen_obj(void) {
    screen_plc = lv_obj_create(NULL);
    create_plc_screen(screen_plc, go_to_home_void_cb);
}

void create_plc_io_screen_obj(void) {
    screen_plc_io = plc_io_create_screen(go_to_home_void_cb);
}

void create_sysinfo_screen(void) {
    screen_sysinfo = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(screen_sysinfo, lv_color_hex(0x1A1A1A), 0);

    lv_obj_t * title = lv_label_create(screen_sysinfo);
    lv_label_set_text(title, "System Info");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_32, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0xFF5555), 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 30);

    sysinfo_label = lv_label_create(screen_sysinfo);
    lv_label_set_text(sysinfo_label, "Reading...");
    lv_obj_set_style_text_font(sysinfo_label, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(sysinfo_label, lv_color_white(), 0);
    lv_obj_align(sysinfo_label, LV_ALIGN_TOP_LEFT, 50, 100);

    lv_obj_t * btn = lv_btn_create(screen_sysinfo);
    lv_obj_set_size(btn, 200, 80);
    lv_obj_align(btn, LV_ALIGN_BOTTOM_MID, 0, -30);

    lv_obj_t * btn_label = lv_label_create(btn);
    lv_label_set_text(btn_label, "<- home");
    lv_obj_center(btn_label);
    lv_obj_add_event_cb(btn, go_to_home_cb, LV_EVENT_CLICKED, NULL);

    sysinfo_timer = lv_timer_create(update_sysinfo_timer, 1000, NULL);
}



/* tick 回调：与 SDK demo 一致，让 LVGL 直接读真实时间，避免手动累加造成节奏抖动 */
static uint32_t lv_systick(void)
{
    static uint64_t start_ms = 0;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t now = (uint64_t)ts.tv_sec * 1000ULL + ts.tv_nsec / 1000000ULL;
    if (start_ms == 0)
        start_ms = now;
    return (uint32_t)(now - start_ms);
}

/* 3. 主函数 */
int main(int argc, char **argv) {
    signal(SIGINT, sig_handler);
    printf(" LVGL App !\n");

    /* 与 SDK demo 对齐：把当前线程提到 SCHED_FIFO 最高优先级，保证刷新节奏稳定 */
    {
        struct sched_param param;
        param.sched_priority = sched_get_priority_max(SCHED_FIFO);
        if (sched_setscheduler(0, SCHED_FIFO, &param) == -1)
            perror("sched_setscheduler failed");
    }

    lv_init();
    lv_tick_set_cb(lv_systick);   /* 和 demo 一样，用回调提供 tick */
    lv_port_disp_init(1024, 600, 0); 
    lv_port_indev_init(0); 

    // 初始化两个页面
    create_home_screen();
    create_func_screen();
    create_serial_screen_obj();
    create_sysinfo_screen();
    create_plc_screen_obj();
    create_plc_io_screen_obj();
    create_duel_screen_obj();
    setting_init(lv_display_get_default(), sysinfo_timer);
    screen_settings = setting_create_screen(go_to_home_cb);

    // 初始化 PWM 硬件，并把初始状态设为关闭
    init_pwm_hardware();
    // 初始化串口助手（/dev/ttyS2 115200）
    init_serial_hardware();
    // 默认加载主页（开机显示主页）
    lv_scr_load(screen_home);

    /* 调试入口：argv[1] = serial / config / modbus 时直接进对应页 */
    if (argc > 1) {
        if (strcmp(argv[1], "serial") == 0) {
            lv_scr_load(screen_serial);
            serial_select_panel(0);
        } else if (strcmp(argv[1], "config") == 0) {
            lv_scr_load(screen_serial);
            serial_select_panel(1);
        } else if (strcmp(argv[1], "modbus") == 0) {
            lv_scr_load(screen_serial);
            serial_select_panel(2);
        } else if (strcmp(argv[1], "plc") == 0) {
            lv_scr_load(screen_plc);
        } else if (strcmp(argv[1], "duel") == 0) {
            duel_ui_resume();
            lv_scr_load(screen_duel);
        }
    }

    /* 主循环：tick 由 lv_tick_set_cb 回调提供，这里只跑 handler，节奏对齐 demo */
    while (!quit) {
        lv_timer_handler();
        usleep(1000);  /* 1ms */
    }

    duel_ui_shutdown();
    plc_ui_shutdown();
    deinit_serial_hardware();

    return 0;
}