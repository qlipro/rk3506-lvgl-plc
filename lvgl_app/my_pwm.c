#define _FILE_OFFSET_BITS 64

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <dirent.h>
#include <limits.h>
#include <time.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/types.h>
#include "my_pwm.h"

#define PWM_CLASS_PATH "/sys/class/pwm"
#define PWM_OF_NODE_NAME "pwm@ff931000"
#define PWM_CHANNEL_INDEX "0"
#define PWM_PERIOD_NS 1000000

/* pin1 = JP4-23 = RM_IO1 = gpio0-1，只在这两个功能之间切 */
#define PINMUX_SELECT_PATH \
    "/sys/kernel/debug/pinctrl/pinctrl-rockchip-pinctrl/pinmux-select"
#define PINMUX_RMIO1_FUNC "rm_io1"
#define PINMUX_GROUP_SPI0_CLK "rm-io1-spi0-clk"
#define PINMUX_GROUP_PWM0_CH1 "rm-io1-pwm0-ch1"

/* RM_IO 路由表：0xff910080 + pin*4，低 7 位是裸功能 ID */
#define RMIO_PAGE_BASE 0xff910000UL
#define RMIO_PAGE_SIZE 0x1000
#define RMIO1_FUNC_OFFSET 0x84
#define RMIO_FUNC_MASK 0x7f
#define RMIO_FUNC_PWM0_CH1 31
#define RMIO_FUNC_SPI0_CLK 67

#define PWM_PINMUX_POLL_MS 500

static char pwm_export_path[PATH_MAX];
static char pwm_channel_path[PATH_MAX];
static int pwm_ready;

/* pinmux 相关：UI 对象 + 防重入标志 + RM_IO 寄存器映射 */
static int pwm_ui_syncing;
static lv_obj_t *pwm_enable_sw;
static lv_obj_t *pwm_mux_sw;
static lv_obj_t *pwm_mux_label;
static int rmio_fd = -1;
static volatile unsigned *rmio_map;
static int pwm_mux_cache = -2;   /* -2 = 尚未同步过 */

/*
 * PLC 持有 Y4 期间，PWM 页的使能开关只读。
 * 这里用独立标志而不是 LV_STATE_DISABLED 作为唯一依据，是因为
 * pwm_ui_sync_state() 会根据 pinmux 反复改 DISABLED，两者会互相覆盖。
 */
static int pwm_plc_locked;

static int find_pwm_chip(void) {
    DIR *dir = opendir(PWM_CLASS_PATH);
    if (!dir) {
        fprintf(stderr, "❌ PWM 无法打开 %s: %s\n",
                PWM_CLASS_PATH, strerror(errno));
        return -1;
    }

    struct dirent *entry;
    int found = 0;
    while ((entry = readdir(dir)) != NULL) {
        if (strncmp(entry->d_name, "pwmchip", 7) != 0)
            continue;

        char of_node_path[PATH_MAX];
        char target[PATH_MAX];
        int length = snprintf(of_node_path, sizeof(of_node_path),
                              PWM_CLASS_PATH "/%s/device/of_node",
                              entry->d_name);
        if (length < 0 || (size_t)length >= sizeof(of_node_path))
            continue;

        ssize_t target_length = readlink(of_node_path, target, sizeof(target) - 1);
        if (target_length < 0)
            continue;
        target[target_length] = '\0';

        const char *node_name = strrchr(target, '/');
        node_name = node_name ? node_name + 1 : target;
        if (strcmp(node_name, PWM_OF_NODE_NAME) != 0)
            continue;

        length = snprintf(pwm_export_path, sizeof(pwm_export_path),
                          PWM_CLASS_PATH "/%s/export", entry->d_name);
        if (length < 0 || (size_t)length >= sizeof(pwm_export_path))
            continue;

        length = snprintf(pwm_channel_path, sizeof(pwm_channel_path),
                          PWM_CLASS_PATH "/%s/pwm" PWM_CHANNEL_INDEX,
                          entry->d_name);
        if (length < 0 || (size_t)length >= sizeof(pwm_channel_path))
            continue;

        found = 1;
        break;
    }

    closedir(dir);
    if (!found) {
        fprintf(stderr, "❌ PWM 未找到设备树节点 %s\n", PWM_OF_NODE_NAME);
        return -1;
    }

    return 0;
}

// 辅助函数：向 sysfs 写入字符串
static int write_sysfs(const char *path, const char *value) {
    int fd = open(path, O_WRONLY);
    if (fd < 0) {
        fprintf(stderr, "❌ PWM 无法打开 %s: %s\n", path, strerror(errno));
        return -1;
    }

    size_t len = strlen(value);
    ssize_t written = write(fd, value, len);
    int saved_errno = errno;
    if (close(fd) < 0 && written == (ssize_t)len) {
        fprintf(stderr, "❌ PWM 无法关闭 %s: %s\n", path, strerror(errno));
        return -1;
    }
    if (written != (ssize_t)len) {
        fprintf(stderr, "❌ PWM 无法写入 %s: %s\n", path,
                written < 0 ? strerror(saved_errno) : "short write");
        return -1;
    }

    return 0;
}

static int write_pwm_attr(const char *attribute, const char *value) {
    char path[PATH_MAX];
    int length = snprintf(path, sizeof(path), "%s/%s",
                          pwm_channel_path, attribute);
    if (length < 0 || (size_t)length >= sizeof(path)) {
        fprintf(stderr, "❌ PWM 属性路径过长: %s\n", attribute);
        return -1;
    }

    return write_sysfs(path, value);
}

/* ==========================================
 * pin1 (RM_IO1) 复用控制
 * ========================================== */

/*
 * 读 RM_IO1 路由寄存器，取低 7 位得到 pin1 当前真实功能 ID。
 * 只能用 mmap：/dev/mem 上 pread 会返回 EFAULT。
 */
static int pwm_pin_read_mux(void) {
    if (!rmio_map) {
        rmio_fd = open("/dev/mem", O_RDWR | O_SYNC);
        if (rmio_fd < 0) {
            fprintf(stderr, "❌ pinmux 无法打开 /dev/mem: %s\n", strerror(errno));
            return -1;
        }

        void *map = mmap(NULL, RMIO_PAGE_SIZE, PROT_READ | PROT_WRITE,
                         MAP_SHARED, rmio_fd, (off_t)RMIO_PAGE_BASE);
        if (map == MAP_FAILED) {
            fprintf(stderr, "❌ pinmux 无法映射 RM_IO 寄存器: %s\n", strerror(errno));
            close(rmio_fd);
            rmio_fd = -1;
            return -1;
        }

        rmio_map = (volatile unsigned *)map;
    }

    return (int)(rmio_map[RMIO1_FUNC_OFFSET / 4] & RMIO_FUNC_MASK);
}

/*
 * 写 pinmux-select，格式必须是 "<group> <function>"。
 * 内核 pinmux_select() 里有 buf[len-1]='\0'，会无条件吃掉最后一个字节，
 * 所以结尾的换行不能省，否则 group 名会被截掉一个字符。
 */
static int pwm_pin_select_group(const char *group) {
    int fd = open(PINMUX_SELECT_PATH, O_WRONLY);
    if (fd < 0) {
        fprintf(stderr, "❌ pinmux 无法打开 %s: %s\n",
                PINMUX_SELECT_PATH, strerror(errno));
        return -1;
    }

    char buf[96];
    int len = snprintf(buf, sizeof(buf), "%s %s\n", group, PINMUX_RMIO1_FUNC);
    if (len < 0 || (size_t)len >= sizeof(buf)) {
        close(fd);
        fprintf(stderr, "❌ pinmux 写入内容过长\n");
        return -1;
    }

    ssize_t written = write(fd, buf, len);
    int saved_errno = errno;
    close(fd);
    if (written != (ssize_t)len) {
        fprintf(stderr, "❌ pinmux 无法写入 %s: %s\n", group,
                written < 0 ? strerror(saved_errno) : "short write");
        return -1;
    }

    return 0;
}

/*
 * 把 pin1 切到 PWM 或 SPI0_CLK，并回读寄存器确认。
 *
 * 顺序很重要：切到 SPI 之前必须先关掉 PWM 输出。
 * rockchip-pwm 驱动在 enable 时会重新 claim 这根脚并把复用改回 PWM，
 * 而 disable 之后它不会自动回滚，所以只能「先关输出，再改复用」。
 */
static int pwm_pin_set_mode(int use_pwm) {
    if (use_pwm) {
        if (pwm_pin_select_group(PINMUX_GROUP_PWM0_CH1) != 0)
            return -1;
    } else {
        if (pwm_ready && write_pwm_attr("enable", "0") != 0)
            return -1;
        if (pwm_pin_select_group(PINMUX_GROUP_SPI0_CLK) != 0)
            return -1;
    }

    int want = use_pwm ? RMIO_FUNC_PWM0_CH1 : RMIO_FUNC_SPI0_CLK;
    int got = pwm_pin_read_mux();
    if (got != want) {
        fprintf(stderr, "❌ pinmux 切换未生效: 期望 %d, 实际 %d\n", want, got);
        return -1;
    }

    return 0;
}

/* 让界面反映引脚的真实状态（含被 PWM 驱动抢回的情况） */
static void pwm_ui_sync_state(void) {
    if (!pwm_mux_sw)
        return;

    int mux = pwm_pin_read_mux();
    if (mux < 0)
        return;

    /* 轮询会频繁调用本函数：状态没变就什么都不做，
     * 否则 lv_label_set_text 会每 500ms 触发一次无意义的重绘。 */
    if (mux == pwm_mux_cache)
        return;
    pwm_mux_cache = mux;

    pwm_ui_syncing = 1;

    if (mux == RMIO_FUNC_PWM0_CH1) {
        lv_obj_add_state(pwm_mux_sw, LV_STATE_CHECKED);
        if (pwm_mux_label)
            lv_label_set_text(pwm_mux_label, "Pin 1 -> PWM0_CH1");
    } else if (mux == RMIO_FUNC_SPI0_CLK) {
        lv_obj_clear_state(pwm_mux_sw, LV_STATE_CHECKED);
        if (pwm_mux_label)
            lv_label_set_text(pwm_mux_label, "Pin 1 -> SPI0_CLK");
    } else {
        lv_obj_clear_state(pwm_mux_sw, LV_STATE_CHECKED);
        if (pwm_mux_label)
            lv_label_set_text(pwm_mux_label, "Pin 1 -> unknown");
    }

    /* 引脚不在 PWM 功能上时，PWM 输出没有意义，直接禁用。
     * PLC 持有 Y4 时同样禁用，避免两个所有者写同一个 enable。 */
    if (pwm_enable_sw) {
        if (mux == RMIO_FUNC_PWM0_CH1 && !pwm_plc_locked) {
            lv_obj_clear_state(pwm_enable_sw, LV_STATE_DISABLED);
        } else {
            lv_obj_add_state(pwm_enable_sw, LV_STATE_DISABLED);
            if (mux != RMIO_FUNC_PWM0_CH1)
                lv_obj_clear_state(pwm_enable_sw, LV_STATE_CHECKED);
        }
    }

    pwm_ui_syncing = 0;
}

static void pwm_pinmux_poll_timer_cb(lv_timer_t *timer) {
    (void)timer;
    pwm_ui_sync_state();
}

/* ==========================================
 * PLC (Y4) 所有权
 * ========================================== */

/* 读 enable，返回 1/0/-1。界面和 PLC 都以实际寄存器为准，不靠缓存。 */
static int pwm_read_enable(void) {
    char path[PATH_MAX];
    int length;

    if (!pwm_ready)
        return -1;
    length = snprintf(path, sizeof(path), "%s/enable", pwm_channel_path);
    if (length < 0 || (size_t)length >= sizeof(path))
        return -1;

    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return -1;
    char value[16];
    ssize_t got = read(fd, value, sizeof(value) - 1);
    int saved_errno = errno;
    close(fd);
    if (got <= 0) {
        errno = saved_errno;
        return -1;
    }
    value[got] = '\0';
    return value[0] == '1' ? 1 : 0;
}

uint8_t pwm_output_get(void) {
    int on = pwm_read_enable();
    return on > 0 ? 1u : 0u;
}

/*
 * 只切 enable，不碰 pinmux：Y4 的语义是"让 PWM 输出生效"，
 * 引脚归属仍由 PWM 页显式选择。
 *
 * rockchip-pwm 驱动在 enable 时会重新 claim pin1 并把复用设回 PWM0_CH1，
 * 因此这里在读回 mux 之前不要求它已经是 PWM —— 打开时反而会顺手纠正。
 * 关闭时不回滚复用，避免 RUN/STOP 反复切 pin。
 */
int pwm_output_set(int on) {
    if (!pwm_ready)
        return -1;

    if (on) {
        if (write_pwm_attr("enable", "1") != 0)
            return -1;
    } else {
        if (write_pwm_attr("enable", "0") != 0)
            return -1;
    }

    int got = pwm_read_enable();
    if (got != (on ? 1 : 0)) {
        fprintf(stderr, "❌ PWM enable 回读不一致: 期望 %d, 实际 %d\n",
                on ? 1 : 0, got);
        return -1;
    }

    /* 让 PWM 页的开关跟着 PLC 的写入走 */
    if (pwm_enable_sw) {
        pwm_ui_syncing = 1;
        if (on)
            lv_obj_add_state(pwm_enable_sw, LV_STATE_CHECKED);
        else
            lv_obj_clear_state(pwm_enable_sw, LV_STATE_CHECKED);
        pwm_ui_syncing = 0;
    }
    return 0;
}

void pwm_ui_set_locked(int locked) {
    pwm_plc_locked = locked ? 1 : 0;

    if (!pwm_enable_sw)
        return;

    pwm_ui_syncing = 1;
    if (pwm_plc_locked) {
        lv_obj_add_state(pwm_enable_sw, LV_STATE_DISABLED);
    } else {
        /* 解锁后由 pinmux 状态决定是否可点 */
        pwm_mux_cache = -2;
    }
    pwm_ui_syncing = 0;

    if (!pwm_plc_locked)
        pwm_ui_sync_state();
}

// 初始化 PWM 底层硬件
void init_pwm_hardware(void) {
    pwm_ready = 0;
    if (find_pwm_chip() != 0)
        return;

    if (access(pwm_channel_path, F_OK) != 0 &&
        write_sysfs(pwm_export_path, PWM_CHANNEL_INDEX) != 0) {
        if (access(pwm_channel_path, F_OK) != 0)
            return;
    }

    for (int attempt = 0; attempt < 100 && access(pwm_channel_path, F_OK) != 0;
         attempt++) {
        const struct timespec delay = { .tv_sec = 0, .tv_nsec = 1000000 };
        nanosleep(&delay, NULL);
    }
    if (access(pwm_channel_path, F_OK) != 0) {
        fprintf(stderr, "❌ PWM 通道未出现: %s\n",
                pwm_channel_path);
        return;
    }

    char enable_path[PATH_MAX];
    int length = snprintf(enable_path, sizeof(enable_path), "%s/enable",
                          pwm_channel_path);
    if (length < 0 || (size_t)length >= sizeof(enable_path)) {
        fprintf(stderr, "❌ PWM enable 属性路径过长\n");
        return;
    }

    char enable_value[16];
    int fd = open(enable_path, O_RDONLY);
    if (fd < 0) {
        fprintf(stderr, "❌ PWM 无法读取 %s: %s\n",
                enable_path, strerror(errno));
        return;
    }
    ssize_t bytes_read = read(fd, enable_value, sizeof(enable_value) - 1);
    int saved_errno = errno;
    close(fd);
    if (bytes_read <= 0) {
        fprintf(stderr, "❌ PWM 无法读取 %s: %s\n", enable_path,
                bytes_read < 0 ? strerror(saved_errno) : "empty value");
        return;
    }
    enable_value[bytes_read] = '\0';

    if (enable_value[0] == '1' &&
        write_pwm_attr("enable", "0") != 0)
        return;

    if (write_pwm_attr("period", "1000000") != 0 ||
        write_pwm_attr("duty_cycle", "0") != 0) { // 1kHz
        return;
    }

    pwm_ready = 1;
    printf("✅ PWM 硬件初始化完成 (默认关闭)\n");

    /* 界面已经建好时才同步；若还没建，等页面创建时再同步 */
    if (pwm_mux_sw)
        pwm_ui_sync_state();
}

// 滑动条事件回调
static void slider_pwm_event_cb(lv_event_t * e) {
    if (!pwm_ready)
        return;

    lv_obj_t * slider = lv_event_get_target(e);
    int val = lv_slider_get_value(slider); 
    int duty_ns = (val * PWM_PERIOD_NS) / 100;
    char buf[32];
    snprintf(buf, sizeof(buf), "%d", duty_ns);
    if (write_pwm_attr("duty_cycle", buf) == 0)
        printf("PWM 占空比已设为: %d%%\n", val);
}

// 开关事件回调
static void switch_pwm_event_cb(lv_event_t * e) {
    if (!pwm_ready || pwm_ui_syncing)
        return;

    lv_obj_t * sw = lv_event_get_target(e);

    /* PLC 运行时 Y4 是这个使能的唯一所有者，界面上任何点击都不生效。
     * 只靠 LV_STATE_DISABLED 不够：触摸事件仍可能进来。 */
    if (pwm_plc_locked) {
        printf("⚠️ PLC 正在运行，Y4 持有 PWM 使能\n");
        pwm_ui_syncing = 1;
        if (pwm_read_enable() > 0)
            lv_obj_add_state(sw, LV_STATE_CHECKED);
        else
            lv_obj_clear_state(sw, LV_STATE_CHECKED);
        pwm_ui_syncing = 0;
        return;
    }

    if (lv_obj_has_state(sw, LV_STATE_CHECKED)) {
        /* PWM 驱动在 enable 时会重新 claim pin1，所以必须先确认复用还在 PWM 上 */
        if (pwm_pin_read_mux() != RMIO_FUNC_PWM0_CH1) {
            printf("⚠️ pin1 当前不在 PWM 功能上，已取消开启\n");
            lv_obj_clear_state(sw, LV_STATE_CHECKED);
            pwm_mux_cache = -2;   /* 强制回读，避免缓存让界面停在错状态 */
            pwm_ui_sync_state();
            return;
        }
        if (write_pwm_attr("enable", "1") == 0)
            printf("🟢 PWM 输出已开启\n");
    } else {
        if (write_pwm_attr("enable", "0") == 0)
            printf("🔴 PWM 输出已关闭\n");
    }
}

// 引脚复用开关回调
static void switch_pinmux_event_cb(lv_event_t * e) {
    if (pwm_ui_syncing)
        return;

    lv_obj_t * sw = lv_event_get_target(e);
    int use_pwm = lv_obj_has_state(sw, LV_STATE_CHECKED);

    if (pwm_pin_set_mode(use_pwm) == 0) {
        printf("🔀 pin1 复用 -> %s\n", use_pwm ? "PWM0_CH1" : "SPI0_CLK");
    } else {
        printf("❌ pin1 复用切换失败\n");
        pwm_mux_cache = -2;   /* 失败时强制回读真实状态 */
    }

    pwm_ui_sync_state();
}

// 按钮点击中转函数，把 void* 强转回函数指针调用
static void back_btn_event_cb(lv_event_t * e) {
    pwm_back_cb_t cb = (pwm_back_cb_t)lv_event_get_user_data(e);
    if (cb) cb();
}

// 创建 PWM 页面 UI
void create_pwm_screen(lv_obj_t * parent_scr, pwm_back_cb_t back_cb) {
    lv_obj_t * scr = parent_scr; // 直接用外部传进来的屏幕对象

    lv_obj_set_style_bg_color(scr, lv_color_hex(0x102010), 0);

    // 标题
    lv_obj_t * title = lv_label_create(scr);
    lv_label_set_text(title, "PWM Control");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_32, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0x00FFCC), 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 40);

    // --- 开关 (Switch) ---
    lv_obj_t * sw_label = lv_label_create(scr);
    lv_label_set_text(sw_label, "Enable PWM:");
    lv_obj_set_style_text_color(sw_label, lv_color_white(), 0);
    lv_obj_align(sw_label, LV_ALIGN_CENTER, -150, -110);

    pwm_enable_sw = lv_switch_create(scr);
    lv_obj_align(pwm_enable_sw, LV_ALIGN_CENTER, 0, -110);
    lv_obj_add_event_cb(pwm_enable_sw, switch_pwm_event_cb,
                        LV_EVENT_VALUE_CHANGED, NULL);

    // --- 引脚复用开关 ---
    lv_obj_t * mux_title = lv_label_create(scr);
    lv_label_set_text(mux_title, "Pin 1 Mux:");
    lv_obj_set_style_text_color(mux_title, lv_color_white(), 0);
    lv_obj_align(mux_title, LV_ALIGN_CENTER, -150, -30);

    pwm_mux_sw = lv_switch_create(scr);
    lv_obj_align(pwm_mux_sw, LV_ALIGN_CENTER, 0, -30);
    lv_obj_add_event_cb(pwm_mux_sw, switch_pinmux_event_cb,
                        LV_EVENT_VALUE_CHANGED, NULL);

    pwm_mux_label = lv_label_create(scr);
    lv_label_set_text(pwm_mux_label, "Pin 1 -> ?");
    lv_obj_set_style_text_color(pwm_mux_label, lv_color_hex(0x00FFCC), 0);
    lv_obj_align(pwm_mux_label, LV_ALIGN_CENTER, 240, -30);

    // --- 滑动条 (Slider) ---
    lv_obj_t * slider_label = lv_label_create(scr);
    lv_label_set_text(slider_label, "Duty Cycle (%):");
    lv_obj_set_style_text_color(slider_label, lv_color_white(), 0);
    lv_obj_align(slider_label, LV_ALIGN_CENTER, -150, 50);

    lv_obj_t * slider = lv_slider_create(scr);
    lv_obj_set_width(slider, 250);
    lv_obj_align(slider, LV_ALIGN_CENTER, 50, 50);
    lv_slider_set_range(slider, 0, 100); 
    lv_slider_set_value(slider, 0, LV_ANIM_OFF); 
    lv_obj_add_event_cb(slider, slider_pwm_event_cb, LV_EVENT_VALUE_CHANGED, NULL);

    // --- 返回按钮 ---
    lv_obj_t * btn = lv_btn_create(scr);
    lv_obj_set_size(btn, 200, 60);
    lv_obj_align(btn, LV_ALIGN_BOTTOM_MID, 0, -30);
    lv_obj_t * btn_label = lv_label_create(btn);
    lv_label_set_text(btn_label, "<- home");
    lv_obj_center(btn_label);
    
    // 传入回调函数指针
    lv_obj_add_event_cb(btn, back_btn_event_cb, LV_EVENT_CLICKED, (void*)back_cb);

    // 显示真实复用状态，并周期性回读（防止被 PWM 驱动改写）
    pwm_ui_sync_state();
    lv_timer_create(pwm_pinmux_poll_timer_cb, PWM_PINMUX_POLL_MS, NULL);
}
