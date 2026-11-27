#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "plc_io_ui.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "plc/plc_io_map.h"
#include "plc/plc_io_rmio.h"

/*
 * X/Y pin assignment page.
 *
 * Layout is two levels for every slot: first the pin, then the function
 * (GPIO or a PWM channel) that the pin carries. The pin list contains every
 * routed RM_IO header pin; the function dropdown offers only what that pin
 * can actually carry.
 *
 * Saving also routes the RM_IO crossbar for PWM assignments, so a pin taken
 * from a peripheral is handed over only when the user asks for it. Every row
 * prints its current assignment on the right.
 *
 * Rows live in a vertical scroll container so the list can grow without the
 * page overlapping the buttons.
 */

#define IO_MAP_DEFAULT_DIR "/userdata/plc"
#define IO_MAP_FILE_NAME "io_map.json"

#define IO_OPT_LEN 1024u
#define IO_MAX_PIN_OPTS 32
#define IO_MAX_FUNC_OPTS 8

static PlcIoMap g_map;
static lv_obj_t *g_status;
static char g_status_text[160];
static plc_io_back_cb_t g_back_cb;
static int g_refreshing;

/* Per-slot option tables. The option strings are static so
 * lv_dropdown_set_options_static can keep pointing at them. */
static char g_pin_opts[PLC_IO_SLOT_COUNT][IO_OPT_LEN];
static int g_pin_opt_idx[PLC_IO_SLOT_COUNT][IO_MAX_PIN_OPTS];
static int g_pin_opt_count[PLC_IO_SLOT_COUNT];

static char g_func_opts[PLC_IO_SLOT_COUNT][IO_OPT_LEN];
static int g_func_opt_idx[PLC_IO_SLOT_COUNT][IO_MAX_FUNC_OPTS];
static int g_func_opt_count[PLC_IO_SLOT_COUNT];

static lv_obj_t *g_pin_dd[PLC_IO_SLOT_COUNT];
static lv_obj_t *g_func_dd[PLC_IO_SLOT_COUNT]; /* NULL for fixed-only slots */
static lv_obj_t *g_inv_sw[PLC_IO_SLOT_COUNT];
static lv_obj_t *g_hold_sw[PLC_IO_SLOT_COUNT];
static lv_obj_t *g_cur_label[PLC_IO_SLOT_COUNT];

static char g_map_path[256];

static void set_status(const char *fmt, ...)
{
    va_list args;

    if (g_status == NULL) {
        return;
    }
    va_start(args, fmt);
    (void)vsnprintf(g_status_text, sizeof(g_status_text), fmt, args);
    va_end(args);
    lv_label_set_text(g_status, g_status_text);
}

static int slot_is_routable(PlcIoSlot slot)
{
    return !plc_io_slot_is_fixed_only(slot);
}

/* Pin list: "none" first, then every header pin the slot may own. Routable
 * slots see fixed GPIO and RM_IO pins together; fixed-only slots see only the
 * plain GPIO pins they can actually drive. */
static void build_pin_options(PlcIoSlot slot)
{
    char *options = g_pin_opts[slot];
    int *indices = g_pin_opt_idx[slot];
    int count = 1;
    int i;

    (void)snprintf(options, IO_OPT_LEN, "none");
    indices[0] = -1;

    for (i = 0; i < plc_io_pin_count(); ++i) {
        const PlcIoPinDef *def = plc_io_pin_at(i);
        size_t used;
        int length;

        if (!def->on_header) {
            continue;
        }
        if (!slot_is_routable(slot) && def->is_rm_io) {
            continue;
        }
        used = strlen(options);
        if (plc_io_rmio_pin_is_free(i)) {
            /* Idle pad: no peripheral owns it, so the EVB default name would
             * be misleading. Show the pin alone. */
            length = snprintf(options + used, IO_OPT_LEN - used,
                              "\nJP4-%u %s", (unsigned)def->jp4_pin,
                              def->name);
        } else {
            length = snprintf(options + used, IO_OPT_LEN - used,
                              "\nJP4-%u %s (%s)", (unsigned)def->jp4_pin,
                              def->name, def->default_func);
        }
        if (length < 0 || (size_t)length >= IO_OPT_LEN - used) {
            break;
        }
        if (count < IO_MAX_PIN_OPTS) {
            indices[count] = i;
        }
        ++count;
    }
    g_pin_opt_count[slot] = count;
}

static int pin_option_index(PlcIoSlot slot, int pin)
{
    int i;

    if (pin < 0) {
        return 0;
    }
    for (i = 0; i < g_pin_opt_count[slot]; ++i) {
        if (g_pin_opt_idx[slot][i] == pin) {
            return i;
        }
    }
    return 0;
}

static void build_function_options(PlcIoSlot slot)
{
    char *options = g_func_opts[slot];
    int *indices = g_func_opt_idx[slot];
    int list[IO_MAX_FUNC_OPTS];
    int count;
    int i;

    options[0] = '\0';
    count = plc_io_legal_functions(slot, g_map.slots[slot].pin, list,
                                   IO_MAX_FUNC_OPTS);
    for (i = 0; i < count; ++i) {
        const PlcIoFunctionDef *fn = plc_io_function_at(list[i]);
        size_t used;
        int length;

        if (fn == NULL) {
            continue;
        }
        used = strlen(options);
        length = snprintf(options + used, IO_OPT_LEN - used, "%s%s",
                          i == 0 ? "" : "\n", fn->name);
        if (length < 0 || (size_t)length >= IO_OPT_LEN - used) {
            break;
        }
        indices[i] = list[i];
    }
    g_func_opt_count[slot] = count;
}

static int function_option_index(PlcIoSlot slot, int func)
{
    int i;

    for (i = 0; i < g_func_opt_count[slot]; ++i) {
        if (g_func_opt_idx[slot][i] == func) {
            return i;
        }
    }
    return g_func_opt_count[slot] > 0 ? 0 : -1;
}

static void update_current_label(PlcIoSlot slot)
{
    const PlcIoAssignment *assign = &g_map.slots[slot];
    char text[128];

    if (assign->pin < 0) {
        (void)snprintf(text, sizeof(text), "not assigned");
    } else {
        const PlcIoPinDef *def = plc_io_pin_at(assign->pin);
        const PlcIoFunctionDef *fn = plc_io_function_at(assign->func);

        (void)snprintf(text, sizeof(text), "JP4-%u %s / %s%s",
                       def != NULL ? (unsigned)def->jp4_pin : 0u,
                       def != NULL ? def->name : "?",
                       fn != NULL ? fn->name : "?",
                       assign->invert != 0u ? "  [inv]" : "");
    }
    lv_label_set_text(g_cur_label[slot], text);
}

static void refresh_slot(PlcIoSlot slot)
{
    const PlcIoAssignment *assign = &g_map.slots[slot];

    g_refreshing = 1;

    build_pin_options(slot);
    lv_dropdown_set_options_static(g_pin_dd[slot], g_pin_opts[slot]);
    lv_dropdown_set_selected(g_pin_dd[slot],
                             pin_option_index(slot, assign->pin));

    /* Fixed-only slots have no function level at all. */
    if (g_func_dd[slot] != NULL) {
        if (assign->pin < 0) {
            lv_dropdown_set_options_static(g_func_dd[slot], "-");
            lv_dropdown_set_selected(g_func_dd[slot], 0);
            lv_obj_add_state(g_func_dd[slot], LV_STATE_DISABLED);
        } else {
            build_function_options(slot);
            lv_dropdown_set_options_static(g_func_dd[slot], g_func_opts[slot]);
            lv_dropdown_set_selected(g_func_dd[slot],
                                     function_option_index(slot, assign->func));
            /* A fixed pin is always GPIO; only a routed pin chooses. */
            if (assign->kind == PLC_IO_KIND_FIXED) {
                lv_obj_add_state(g_func_dd[slot], LV_STATE_DISABLED);
            } else {
                lv_obj_clear_state(g_func_dd[slot], LV_STATE_DISABLED);
            }
        }
    }

    if (assign->pin < 0) {
        lv_obj_add_state(g_inv_sw[slot], LV_STATE_DISABLED);
    } else {
        lv_obj_clear_state(g_inv_sw[slot], LV_STATE_DISABLED);
    }
    if (assign->invert != 0u) {
        lv_obj_add_state(g_inv_sw[slot], LV_STATE_CHECKED);
    } else {
        lv_obj_clear_state(g_inv_sw[slot], LV_STATE_CHECKED);
    }

    if (assign->pin < 0) {
        lv_obj_add_state(g_hold_sw[slot], LV_STATE_DISABLED);
    } else {
        lv_obj_clear_state(g_hold_sw[slot], LV_STATE_DISABLED);
    }
    if (assign->hold != 0u) {
        lv_obj_add_state(g_hold_sw[slot], LV_STATE_CHECKED);
    } else {
        lv_obj_clear_state(g_hold_sw[slot], LV_STATE_CHECKED);
    }

    update_current_label(slot);
    g_refreshing = 0;
}

static void refresh_all(void)
{
    int i;

    for (i = 0; i < (int)PLC_IO_SLOT_COUNT; ++i) {
        refresh_slot((PlcIoSlot)i);
    }
}

static void pin_changed_cb(lv_event_t *event)
{
    PlcIoSlot slot = (PlcIoSlot)(intptr_t)lv_event_get_user_data(event);
    int selected = lv_dropdown_get_selected(g_pin_dd[slot]);
    int pin;
    PlcDiagnostic diag;
    PlcStatus status;

    if (g_refreshing) {
        return;
    }
    if (selected < 0 || selected >= g_pin_opt_count[slot]) {
        return;
    }
    pin = g_pin_opt_idx[slot][selected];
    status = plc_io_map_set(&g_map, slot, pin, -1, &diag);
    if (status != PLC_OK) {
        set_status("%s rejected: %s", plc_io_slot_name(slot), diag.message);
        refresh_slot(slot);
        return;
    }
    if (pin < 0) {
        set_status("%s cleared", plc_io_slot_name(slot));
    } else {
        set_status("%s -> %s", plc_io_slot_name(slot),
                   plc_io_pin_at(pin)->name);
    }
    refresh_slot(slot);
}

static void function_changed_cb(lv_event_t *event)
{
    PlcIoSlot slot = (PlcIoSlot)(intptr_t)lv_event_get_user_data(event);
    int selected = lv_dropdown_get_selected(g_func_dd[slot]);
    int func;
    PlcDiagnostic diag;
    PlcStatus status;

    if (g_refreshing || g_func_dd[slot] == NULL) {
        return;
    }
    if (g_map.slots[slot].pin < 0 || selected < 0 ||
        selected >= g_func_opt_count[slot]) {
        return;
    }
    func = g_func_opt_idx[slot][selected];
    status = plc_io_map_set(&g_map, slot, g_map.slots[slot].pin, func, &diag);
    if (status != PLC_OK) {
        set_status("%s function rejected: %s", plc_io_slot_name(slot),
                   diag.message);
        refresh_slot(slot);
        return;
    }
    set_status("%s function -> %s", plc_io_slot_name(slot),
               plc_io_function_at(func)->name);
    refresh_slot(slot);
}

static void invert_changed_cb(lv_event_t *event)
{
    PlcIoSlot slot = (PlcIoSlot)(intptr_t)lv_event_get_user_data(event);

    if (g_refreshing) {
        return;
    }
    if (g_map.slots[slot].kind == PLC_IO_KIND_NONE) {
        return;
    }
    g_map.slots[slot].invert =
        lv_obj_has_state(g_inv_sw[slot], LV_STATE_CHECKED) ? 1u : 0u;
    update_current_label(slot);
    set_status("%s invert = %u", plc_io_slot_name(slot),
               g_map.slots[slot].invert);
}

static void hold_changed_cb(lv_event_t *event)
{
    PlcIoSlot slot = (PlcIoSlot)(intptr_t)lv_event_get_user_data(event);

    if (g_refreshing) {
        return;
    }
    if (g_map.slots[slot].kind == PLC_IO_KIND_NONE) {
        return;
    }
    g_map.slots[slot].hold =
        lv_obj_has_state(g_hold_sw[slot], LV_STATE_CHECKED) ? 1u : 0u;
    update_current_label(slot);
    set_status("%s hold = %u", plc_io_slot_name(slot),
               g_map.slots[slot].hold);
}

/* ---------- persistence ---------- */

/* Create every directory component of the first `prefix` bytes of path
 * (i.e. the directory part of a file path, without the file name). */
static void ensure_dir_prefix(const char *path, size_t prefix)
{
    char buffer[256];
    size_t length;
    size_t i;

    if (prefix == 0u || prefix + 1u > sizeof(buffer)) {
        return;
    }
    memcpy(buffer, path, prefix);
    buffer[prefix] = '\0';
    length = prefix;
    if (length > 1u && buffer[length - 1u] == '/') {
        buffer[length - 1u] = '\0';
        --length;
    }
    for (i = 1u; i < length; ++i) {
        if (buffer[i] == '/') {
            buffer[i] = '\0';
            if (mkdir(buffer, 0755) != 0 && errno != EEXIST) {
                return;
            }
            buffer[i] = '/';
        }
    }
    (void)mkdir(buffer, 0755);
}

static int save_map(void)
{
    char buffer[PLC_IO_JSON_BUFFER_SIZE];
    char tmp_path[320];
    PlcDiagnostic diag;
    int fd;
    int mux_ok;
    ssize_t written;

    if (plc_io_map_to_json(&g_map, buffer, sizeof(buffer), &diag) != PLC_OK) {
        set_status("SAVE failed: %s", diag.message);
        return -1;
    }
    /* Hand the PWM pins over to their RM_IO channel now, not ahead of time. */
    mux_ok = plc_io_rmio_apply(&g_map) == 0;
    {
        /* Strip the file name to get the directory for the temp file. */
        const char *slash = strrchr(g_map_path, '/');
        size_t prefix = slash != NULL ? (size_t)(slash - g_map_path) + 1u : 0u;

        if (prefix + 16u >= sizeof(tmp_path)) {
            set_status("SAVE failed: path too long");
            return -1;
        }
        ensure_dir_prefix(g_map_path, prefix);
        memcpy(tmp_path, g_map_path, prefix);
        memcpy(tmp_path + prefix, "io_map.tmp", 11u);
    }

    fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        set_status("SAVE failed: cannot open %s", tmp_path);
        return -1;
    }
    written = write(fd, buffer, strlen(buffer));
    if (written < 0 || (size_t)written != strlen(buffer)) {
        close(fd);
        set_status("SAVE failed: short write");
        return -1;
    }
    if (fsync(fd) != 0) {
        close(fd);
        set_status("SAVE failed: fsync");
        return -1;
    }
    close(fd);
    if (rename(tmp_path, g_map_path) != 0) {
        set_status("SAVE failed: rename");
        return -1;
    }
    set_status(mux_ok ? "Saved to %s" : "Saved to %s (pinmux routing failed)",
               g_map_path);
    return 0;
}

static int load_map(void)
{
    char buffer[PLC_IO_JSON_BUFFER_SIZE];
    int fd;
    ssize_t got;
    size_t total = 0;
    PlcDiagnostic diag;
    PlcStatus status;

    fd = open(g_map_path, O_RDONLY);
    if (fd < 0) {
        /* First run: no file yet. Still populate the dropdowns from the
         * empty map, otherwise they keep LVGL's default Option 1/2/3. */
        set_status("No saved map at %s", g_map_path);
        refresh_all();
        return -1;
    }
    for (;;) {
        if (total + 1u >= sizeof(buffer)) {
            close(fd);
            set_status("LOAD failed: file too large");
            return -1;
        }
        got = read(fd, buffer + total, sizeof(buffer) - total - 1u);
        if (got < 0) {
            close(fd);
            set_status("LOAD failed: read error");
            return -1;
        }
        if (got == 0) {
            break;
        }
        total += (size_t)got;
    }
    close(fd);
    buffer[total] = '\0';

    plc_io_map_init(&g_map);
    status = plc_io_map_from_json(&g_map, buffer, &diag);
    if (status != PLC_OK) {
        set_status("LOAD failed: %s", diag.message);
        plc_io_map_init(&g_map);
        refresh_all();
        return -1;
    }
    (void)plc_io_rmio_apply(&g_map);
    refresh_all();
    set_status("Loaded %s", g_map_path);
    return 0;
}

static void save_btn_cb(lv_event_t *event)
{
    (void)event;
    (void)save_map();
}

static void load_btn_cb(lv_event_t *event)
{
    (void)event;
    (void)load_map();
}

static void clear_btn_cb(lv_event_t *event)
{
    (void)event;
    plc_io_map_init(&g_map);
    refresh_all();
    set_status("I/O map cleared");
}

static void back_btn_cb(lv_event_t *event)
{
    (void)event;
    if (g_back_cb != NULL) {
        g_back_cb();
    }
}

/* ---------- layout ---------- */

static void make_row(lv_obj_t *parent, PlcIoSlot slot)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_t *slot_label;

    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_set_style_pad_all(row, 4, 0);
    lv_obj_set_style_pad_gap(row, 8, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_START);

    slot_label = lv_label_create(row);
    lv_label_set_text(slot_label, plc_io_slot_name(slot));
    lv_obj_set_style_text_color(slot_label, lv_color_white(), 0);
    lv_obj_set_width(slot_label, 36);

    g_pin_dd[slot] = lv_dropdown_create(row);
    lv_obj_set_width(g_pin_dd[slot], slot_is_routable(slot) ? 250 : 340);
    lv_obj_add_event_cb(g_pin_dd[slot], pin_changed_cb,
                        LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)slot);

    if (slot_is_routable(slot)) {
        g_func_dd[slot] = lv_dropdown_create(row);
        lv_obj_set_width(g_func_dd[slot], 160);
        lv_obj_add_event_cb(g_func_dd[slot], function_changed_cb,
                            LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)slot);
    } else {
        g_func_dd[slot] = NULL;
    }

    g_inv_sw[slot] = lv_switch_create(row);
    lv_obj_set_size(g_inv_sw[slot], 50, 26);
    lv_obj_add_event_cb(g_inv_sw[slot], invert_changed_cb,
                        LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)slot);

    g_hold_sw[slot] = lv_switch_create(row);
    lv_obj_set_size(g_hold_sw[slot], 50, 26);
    lv_obj_add_event_cb(g_hold_sw[slot], hold_changed_cb,
                        LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)slot);

    g_cur_label[slot] = lv_label_create(row);
    lv_obj_set_style_text_color(g_cur_label[slot], lv_color_hex(0x8899AA), 0);
    lv_obj_set_flex_grow(g_cur_label[slot], 1);
}

lv_obj_t *plc_io_create_screen(plc_io_back_cb_t back_cb)
{
    const char *base = getenv("PLC_IO_DIR");
    lv_obj_t *screen;
    lv_obj_t *title;
    lv_obj_t *header;
    lv_obj_t *rows;
    lv_obj_t *btn;
    int i;

    g_back_cb = back_cb;
    plc_io_map_init(&g_map);
    for (i = 0; i < (int)PLC_IO_SLOT_COUNT; ++i) {
        g_func_dd[i] = NULL;
    }

    if (base == NULL || base[0] == '\0') {
        base = IO_MAP_DEFAULT_DIR;
    }
    (void)snprintf(g_map_path, sizeof(g_map_path), "%s/%s", base,
                   IO_MAP_FILE_NAME);

    screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x101820), 0);
    lv_obj_clear_flag(screen, LV_OBJ_FLAG_SCROLLABLE);

    title = lv_label_create(screen);
    lv_label_set_text(title, "PLC I/O Map");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_32, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0x00FFCC), 0);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 40, 8);

    header = lv_label_create(screen);
    lv_label_set_text(header,
                      "Slot  Pin                        "
                      "Function   Inv  Hold  Current");
    lv_obj_set_style_text_color(header, lv_color_hex(0x8899AA), 0);
    lv_obj_align(header, LV_ALIGN_TOP_LEFT, 40, 54);

    /* Rows scroll vertically; title and buttons stay fixed. */
    rows = lv_obj_create(screen);
    lv_obj_set_pos(rows, 40, 78);
    lv_obj_set_size(rows, 944, 396);
    lv_obj_set_style_bg_opa(rows, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(rows, 0, 0);
    lv_obj_set_style_pad_all(rows, 4, 0);
    lv_obj_set_style_pad_row(rows, 6, 0);
    lv_obj_add_flag(rows, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(rows, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(rows, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_flex_flow(rows, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(rows, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START);

    for (i = 0; i < (int)PLC_IO_SLOT_COUNT; ++i) {
        make_row(rows, (PlcIoSlot)i);
    }

    btn = lv_btn_create(screen);
    lv_obj_set_size(btn, 170, 54);
    lv_obj_align(btn, LV_ALIGN_BOTTOM_LEFT, 40, -12);
    {
        lv_obj_t *label = lv_label_create(btn);

        lv_label_set_text(label, "SAVE");
        lv_obj_center(label);
    }
    lv_obj_add_event_cb(btn, save_btn_cb, LV_EVENT_CLICKED, NULL);

    btn = lv_btn_create(screen);
    lv_obj_set_size(btn, 170, 54);
    lv_obj_align(btn, LV_ALIGN_BOTTOM_LEFT, 230, -12);
    {
        lv_obj_t *label = lv_label_create(btn);

        lv_label_set_text(label, "LOAD");
        lv_obj_center(label);
    }
    lv_obj_add_event_cb(btn, load_btn_cb, LV_EVENT_CLICKED, NULL);

    btn = lv_btn_create(screen);
    lv_obj_set_size(btn, 170, 54);
    lv_obj_align(btn, LV_ALIGN_BOTTOM_LEFT, 420, -12);
    {
        lv_obj_t *label = lv_label_create(btn);

        lv_label_set_text(label, "CLEAR");
        lv_obj_center(label);
    }
    lv_obj_add_event_cb(btn, clear_btn_cb, LV_EVENT_CLICKED, NULL);

    btn = lv_btn_create(screen);
    lv_obj_set_size(btn, 170, 54);
    lv_obj_align(btn, LV_ALIGN_BOTTOM_RIGHT, -40, -12);
    {
        lv_obj_t *label = lv_label_create(btn);

        lv_label_set_text(label, "<- home");
        lv_obj_center(label);
    }
    lv_obj_add_event_cb(btn, back_btn_cb, LV_EVENT_CLICKED, NULL);

    g_status = lv_label_create(screen);
    lv_obj_set_style_text_color(g_status, lv_color_hex(0xFFCC66), 0);
    lv_obj_align(g_status, LV_ALIGN_TOP_LEFT, 40, 480);

    (void)load_map();

    return screen;
}
