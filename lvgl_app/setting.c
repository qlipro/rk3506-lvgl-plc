#include "setting.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define BACKLIGHT_BRIGHTNESS_PATH "/sys/class/backlight/backlight/brightness"
#define BACKLIGHT_MAX_PATH "/sys/class/backlight/backlight/max_brightness"
#define IDLE_TIMEOUT_CONFIG_PATH "/root/.lvgl_idle_timeout_sec"
#define BRIGHTNESS_CONFIG_PATH "/root/.lvgl_backlight_brightness"
#define DEFAULT_IDLE_TIMEOUT_SEC 60U
#define DEFAULT_BRIGHTNESS 200
#define IDLE_CHECK_INTERVAL_MS 250U

static const uint32_t idle_timeout_options[] = {
    30, 60, 120, 180, 240, 300, 360, 420, 480, 540, 600
};
static const char idle_timeout_option_labels[] =
    "30 seconds\n1 minute\n2 minutes\n3 minutes\n4 minutes\n5 minutes\n"
    "6 minutes\n7 minutes\n8 minutes\n9 minutes\n10 minutes";

static lv_display_t *setting_display;
static lv_timer_t *refresh_timer;
static lv_timer_t *background_timer;
static lv_obj_t *brightness_slider;
static lv_obj_t *brightness_value_label;
static setting_back_cb_t back_callback;
static uint32_t idle_timeout_sec = DEFAULT_IDLE_TIMEOUT_SEC;
static int brightness_level = -1;
static int brightness_max = -1;
static bool display_asleep;

static int read_integer_file(const char *path, int *value)
{
    FILE *file = fopen(path, "r");
    if (!file) {
        fprintf(stderr, "Cannot open %s: %s\n", path, strerror(errno));
        return -1;
    }

    int result = fscanf(file, "%d", value);
    int saved_errno = errno;
    int read_error = ferror(file);
    int close_result = fclose(file);
    if (result != 1) {
        fprintf(stderr, "Cannot read integer from %s: %s\n", path,
                read_error ? strerror(saved_errno) : "invalid value");
        return -1;
    }
    if (close_result != 0) {
        fprintf(stderr, "Cannot close %s: %s\n", path, strerror(errno));
        return -1;
    }

    return 0;
}

static int read_optional_config(const char *path, int *value)
{
    FILE *file = fopen(path, "r");
    if (!file) {
        if (errno == ENOENT)
            return 1;
        fprintf(stderr, "Cannot open %s: %s\n", path, strerror(errno));
        return -1;
    }

    int result = fscanf(file, "%d", value);
    int saved_errno = errno;
    int read_error = ferror(file);
    int close_result = fclose(file);
    if (result != 1) {
        fprintf(stderr, "Cannot read integer from %s: %s\n", path,
                read_error ? strerror(saved_errno) : "invalid value");
        return -1;
    }
    if (close_result != 0) {
        fprintf(stderr, "Cannot close %s: %s\n", path, strerror(errno));
        return -1;
    }
    return 0;
}

static int write_integer_file(const char *path, int value)
{
    char text[16];
    int length = snprintf(text, sizeof(text), "%d", value);
    if (length < 0 || (size_t)length >= sizeof(text)) {
        fprintf(stderr, "Invalid integer for %s\n", path);
        return -1;
    }

    int fd = open(path, O_WRONLY);
    if (fd < 0) {
        fprintf(stderr, "Cannot open %s: %s\n", path, strerror(errno));
        return -1;
    }

    ssize_t written = write(fd, text, (size_t)length);
    int saved_errno = errno;
    int close_result = close(fd);
    if (written != length) {
        fprintf(stderr, "Cannot write %s: %s\n", path,
                written < 0 ? strerror(saved_errno) : "short write");
        return -1;
    }
    if (close_result != 0) {
        fprintf(stderr, "Cannot close %s: %s\n", path, strerror(errno));
        return -1;
    }

    return 0;
}

static void save_integer_config(const char *path, uint32_t value)
{
    char text[16];
    int length = snprintf(text, sizeof(text), "%u\n", value);
    if (length < 0 || (size_t)length >= sizeof(text)) {
        fprintf(stderr, "Invalid config value for %s\n", path);
        return;
    }

    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) {
        fprintf(stderr, "Cannot save %s: %s\n", path, strerror(errno));
        return;
    }

    ssize_t written = write(fd, text, (size_t)length);
    int saved_errno = errno;
    int close_result = close(fd);
    if (written != length) {
        fprintf(stderr, "Cannot write %s: %s\n", path,
                written < 0 ? strerror(saved_errno) : "short write");
    } else if (close_result != 0) {
        fprintf(stderr, "Cannot close %s: %s\n", path, strerror(errno));
    }
}

static bool is_idle_timeout_supported(uint32_t seconds)
{
    for (size_t i = 0;
         i < sizeof(idle_timeout_options) / sizeof(idle_timeout_options[0]);
         ++i) {
        if (seconds == idle_timeout_options[i])
            return true;
    }
    return false;
}

static void load_settings(void)
{
    int saved_value;
    if (read_optional_config(IDLE_TIMEOUT_CONFIG_PATH, &saved_value) == 0) {
        if (saved_value > 0 &&
            is_idle_timeout_supported((uint32_t)saved_value)) {
            idle_timeout_sec = (uint32_t)saved_value;
        } else {
            fprintf(stderr, "Idle timeout config out of range; using default\n");
        }
    }

    if (read_integer_file(BACKLIGHT_MAX_PATH, &brightness_max) != 0 ||
        brightness_max <= 0) {
        brightness_max = -1;
        return;
    }

    if (read_integer_file(BACKLIGHT_BRIGHTNESS_PATH, &brightness_level) != 0 ||
        brightness_level < 0 || brightness_level > brightness_max) {
        brightness_level = -1;
        return;
    }

    int config_result = read_optional_config(BRIGHTNESS_CONFIG_PATH, &saved_value);
    if (config_result == 0) {
        if (saved_value > 0 && saved_value <= brightness_max) {
            brightness_level = saved_value;
            if (write_integer_file(BACKLIGHT_BRIGHTNESS_PATH,
                                   brightness_level) != 0)
                brightness_level = -1;
        } else {
            fprintf(stderr, "Backlight config out of range; using current value\n");
        }
    } else if (config_result == 1 && brightness_level == 0) {
        brightness_level = DEFAULT_BRIGHTNESS < brightness_max ?
                           DEFAULT_BRIGHTNESS : brightness_max;
        if (write_integer_file(BACKLIGHT_BRIGHTNESS_PATH,
                               brightness_level) != 0)
            brightness_level = -1;
    }
}

static void update_brightness_label(int value)
{
    if (!brightness_value_label)
        return;

    char text[32];
    snprintf(text, sizeof(text), "%d / %d", value, brightness_max);
    lv_label_set_text(brightness_value_label, text);
}

static void idle_timeout_changed_cb(lv_event_t *event)
{
    lv_obj_t *dropdown = lv_event_get_target(event);
    uint32_t selected = lv_dropdown_get_selected(dropdown);
    if (selected >= sizeof(idle_timeout_options) / sizeof(idle_timeout_options[0])) {
        fprintf(stderr, "Invalid idle timeout selection: %u\n", selected);
        return;
    }

    idle_timeout_sec = idle_timeout_options[selected];
    save_integer_config(IDLE_TIMEOUT_CONFIG_PATH, idle_timeout_sec);
    printf("Idle sleep timeout set to %u seconds\n", idle_timeout_sec);
}

static void brightness_changed_cb(lv_event_t *event)
{
    (void)event;
    if (!brightness_slider || brightness_max < 1)
        return;

    int value = (int)lv_slider_get_value(brightness_slider);
    if (write_integer_file(BACKLIGHT_BRIGHTNESS_PATH, value) != 0)
        return;

    brightness_level = value;
    update_brightness_label(value);
}

static void brightness_released_cb(lv_event_t *event)
{
    (void)event;
    if (brightness_level > 0)
        save_integer_config(BRIGHTNESS_CONFIG_PATH,
                            (uint32_t)brightness_level);
}

static void enter_display_sleep(void)
{
    if (brightness_level < 1 ||
        write_integer_file(BACKLIGHT_BRIGHTNESS_PATH, 0) != 0)
        return;

    if (refresh_timer)
        lv_timer_pause(refresh_timer);
    if (background_timer)
        lv_timer_pause(background_timer);

    display_asleep = true;
    printf("Display sleeping after %u seconds of inactivity\n",
           idle_timeout_sec);
}

static void wake_display(void)
{
    if (brightness_level > 0 &&
        write_integer_file(BACKLIGHT_BRIGHTNESS_PATH, brightness_level) != 0)
        fprintf(stderr, "Failed to restore backlight after touch\n");

    if (refresh_timer)
        lv_timer_resume(refresh_timer);
    if (background_timer)
        lv_timer_resume(background_timer);
    lv_obj_invalidate(lv_screen_active());

    display_asleep = false;
    printf("Display awake\n");
}

static void idle_monitor_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    if (!setting_display)
        return;

    uint32_t inactive_ms = lv_display_get_inactive_time(setting_display);
    if (!display_asleep && inactive_ms >= idle_timeout_sec * 1000U)
        enter_display_sleep();
    else if (display_asleep && inactive_ms < idle_timeout_sec * 1000U)
        wake_display();
}

static void back_button_cb(lv_event_t *event)
{
    if (back_callback)
        back_callback(event);
}

void setting_init(lv_display_t *display, lv_timer_t *timer)
{
    setting_display = display;
    background_timer = timer;
    load_settings();

    if (!setting_display || brightness_level < 0) {
        fprintf(stderr, "Idle display sleep unavailable: backlight not initialized\n");
        return;
    }

    refresh_timer = lv_display_get_refr_timer(setting_display);
    if (!refresh_timer) {
        fprintf(stderr, "Cannot get LVGL refresh timer; idle sleep disabled\n");
        return;
    }

    lv_timer_create(idle_monitor_timer_cb, IDLE_CHECK_INTERVAL_MS, NULL);
}

lv_obj_t *setting_create_screen(setting_back_cb_t back_cb)
{
    back_callback = back_cb;
    lv_obj_t *screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x002040), 0);

    lv_obj_t *title = lv_label_create(screen);
    lv_label_set_text(title, "Settings");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_32, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0x00FFCC), 0);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 60, 30);

    lv_obj_t *timeout_label = lv_label_create(screen);
    lv_label_set_text(timeout_label, "Sleep after inactivity:");
    lv_obj_set_style_text_color(timeout_label, lv_color_white(), 0);
    lv_obj_align(timeout_label, LV_ALIGN_TOP_LEFT, 60, 115);

    lv_obj_t *timeout_dropdown = lv_dropdown_create(screen);
    lv_dropdown_set_options_static(timeout_dropdown, idle_timeout_option_labels);
    uint32_t selected = 1;
    for (size_t i = 0;
         i < sizeof(idle_timeout_options) / sizeof(idle_timeout_options[0]);
         ++i) {
        if (idle_timeout_sec == idle_timeout_options[i]) {
            selected = (uint32_t)i;
            break;
        }
    }
    lv_dropdown_set_selected(timeout_dropdown, selected);
    lv_obj_set_width(timeout_dropdown, 300);
    lv_obj_align(timeout_dropdown, LV_ALIGN_TOP_LEFT, 60, 150);
    lv_obj_add_event_cb(timeout_dropdown, idle_timeout_changed_cb,
                        LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *brightness_label = lv_label_create(screen);
    lv_label_set_text(brightness_label, "Backlight brightness:");
    lv_obj_set_style_text_color(brightness_label, lv_color_white(), 0);
    lv_obj_align(brightness_label, LV_ALIGN_TOP_LEFT, 60, 235);

    brightness_value_label = lv_label_create(screen);
    lv_obj_set_style_text_color(brightness_value_label, lv_color_white(), 0);
    lv_obj_align(brightness_value_label, LV_ALIGN_TOP_LEFT, 60, 270);

    if (brightness_max > 1 && brightness_level > 0) {
        brightness_slider = lv_slider_create(screen);
        lv_slider_set_range(brightness_slider, 1, brightness_max);
        lv_slider_set_value(brightness_slider, brightness_level, LV_ANIM_OFF);
        lv_obj_set_width(brightness_slider, 500);
        lv_obj_align(brightness_slider, LV_ALIGN_TOP_LEFT, 60, 310);
        lv_obj_add_event_cb(brightness_slider, brightness_changed_cb,
                            LV_EVENT_VALUE_CHANGED, NULL);
        lv_obj_add_event_cb(brightness_slider, brightness_released_cb,
                            LV_EVENT_RELEASED, NULL);
        update_brightness_label(brightness_level);
    } else {
        lv_label_set_text(brightness_value_label, "Backlight control unavailable");
        fprintf(stderr, "Backlight slider unavailable\n");
    }

    lv_obj_t *back_button = lv_btn_create(screen);
    lv_obj_set_size(back_button, 200, 70);
    lv_obj_align(back_button, LV_ALIGN_BOTTOM_LEFT, 60, -25);
    lv_obj_t *back_label = lv_label_create(back_button);
    lv_label_set_text(back_label, "<- home");
    lv_obj_center(back_label);
    lv_obj_add_event_cb(back_button, back_button_cb, LV_EVENT_CLICKED, NULL);

    return screen;
}
