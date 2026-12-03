#include "plc_ui.h"

#include "my_pwm.h"
#include "plc/plc.h"
#include "plc/plc_runtime.h"
#include "plc/plc_program.h"
#include "plc/plc_layout.h"
#include "plc/plc_store.h"
#include "plc/plc_io_map.h"
#include "plc/plc_io_rmio.h"
#include "plc/plc_io_gpiod.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/*
 * AutoShop-style ladder editor.
 *
 * This file is the UI/model layer only. The relay VM is in plc/ and is kept
 * independent of LVGL. The scan runs in the dedicated plc_runtime thread;
 * the UI only pushes simulated inputs and reads complete snapshots.
 */

#define RUNG_COUNT ((int)PLC_MODEL_RUNGS)
#define BRANCH_COUNT ((int)PLC_MODEL_BRANCHES)
#define CONTACT_COLS ((int)PLC_MODEL_CONTACTS)

/*
 * Canvas geometry. Every rung is laid out by plc_layout.c, so its height is
 * not fixed: a rung with nested parallel branches grows by one row per
 * branch and the rungs below it move down. All positions below are derived
 * from the layout, never from the model's slot number.
 */
#define ROW_H 36
#define CELL_H 34
#define RUNG_GAP 8
#define RUNG_TOP 6
#define CELL_W 64
#define CELL_X(c) (37 + (c) * 67)
#define BOUND_X(c) (36 + (c) * 67)
#define COIL_X 522
#define COIL_W 96
#define CANVAS_W 636
#define CANVAS_H 346

#define C_BG 0x17191D
#define C_PANEL 0x22252A
#define C_CANVAS 0x1A1D21
#define C_CELL 0x24282E
#define C_CELL_ACTIVE 0x1E3327
#define C_BORDER 0x3A4048
#define C_GRID 0x343A42
#define C_TEXT 0xE7E9EC
#define C_MUTED 0x8A919B
#define C_ACCENT 0x3D8BFF
#define C_GREEN 0x55D66B
#define C_ORANGE 0xF5A623
#define C_RED 0xE5484D
#define C_COIL 0x4DA3FF

/* The ladder model is shared with the project layer (plc_program.h); the
 * editor edits PlcRung values directly so save/load is a plain copy. */
typedef PlcCoilType CoilType;
typedef PlcContactType ContactType;
typedef PlcContactCell ContactCell;
typedef PlcBranch Branch;
typedef PlcRung Rung;

typedef struct {
    uint8_t rung;
    uint8_t block;  /* PLC_NO_BLOCK for the rung chain */
    uint8_t branch;
    uint8_t slot;
    uint8_t is_coil;
} CellRef;

typedef struct {
    PlcDevice device;
    uint16_t address;
} AddrOption;

typedef enum {
    TOOL_NO = 0,
    TOOL_NC,
    TOOL_OUT,
    TOOL_SET,
    TOOL_RST,
    TOOL_TON,
    TOOL_DELETE,
    TOOL_CLEAR
} EditTool;

static lv_obj_t *g_screen;

/*
 * The canvas is rebuilt from the layout whenever the model changes. A layout
 * cell is one real contact; `g_cell_*` after `g_real_cell_count` are the
 * insertion points of empty chains, which stay clickable so a branch can be
 * started without a special "open" mode.
 */
static lv_obj_t *g_canvas_content;
static PlcLayout g_layouts[RUNG_COUNT];
static int g_rung_y[RUNG_COUNT];
static lv_obj_t *g_cell_objs[RUNG_COUNT][PLC_LAYOUT_MAX_CELLS];
static lv_obj_t *g_cell_type_labels[RUNG_COUNT][PLC_LAYOUT_MAX_CELLS];
static lv_obj_t *g_cell_addr_labels[RUNG_COUNT][PLC_LAYOUT_MAX_CELLS];
static CellRef g_cell_refs[RUNG_COUNT][PLC_LAYOUT_MAX_CELLS];
static int g_real_cell_count[RUNG_COUNT];
static int g_cell_count[RUNG_COUNT];

static lv_obj_t *g_coil_cells[RUNG_COUNT];
static lv_obj_t *g_coil_type_labels[RUNG_COUNT];
static lv_obj_t *g_coil_addr_labels[RUNG_COUNT];
static CellRef g_coil_refs[RUNG_COUNT];

/* One movable cursor for a selected yet empty slot. It is created once and
 * only moved, so selecting a cell never has to rebuild the canvas. */
static lv_obj_t *g_cursor_cell;
static lv_obj_t *g_cursor_type_label;
static lv_obj_t *g_cursor_addr_label;
static CellRef g_cursor_ref;

static lv_obj_t *g_dir_btns[4];
static lv_obj_t *g_level_label;

static Rung g_rungs[RUNG_COUNT];
static int g_selected_rung = -1;
static uint8_t g_selected_block = PLC_NO_BLOCK;
static uint8_t g_selected_branch = 0;
static uint8_t g_selected_slot = 0;
static int g_selected_is_coil;

static lv_obj_t *g_sel_label;
static lv_obj_t *g_kind_label;
static lv_obj_t *g_addr_dropdown;
static lv_obj_t *g_monitor_label;
static lv_obj_t *g_scan_label;
static lv_obj_t *g_status_label;
static lv_obj_t *g_run_button;
static lv_obj_t *g_run_label;
static lv_obj_t *g_input_switches[4];

static AddrOption g_contact_options[96];
static AddrOption g_coil_options[96];
static AddrOption g_timer_options[32];
static int g_contact_option_count;
static int g_coil_option_count;
static int g_timer_option_count;
static char g_dropdown_text[1024];
static int g_dropdown_is_coil;
static int g_dropdown_is_timer;
static int g_updating_dropdown;

/* TON delay is typed as a number of milliseconds. The same shared keyboard
 * as the project name is reused in numeric mode. */
static lv_obj_t *g_time_ta;
static int g_time_edit_rung = -1;
static uint32_t g_time_edit_backup;
#define TON_TIME_MAX_MS 2147483647ul

static PlcService *g_service;
static PlcIoGpiod *g_gpiod;
static PlcIoMap g_io_map;
static int g_io_bound;
static PlcSnapshot g_snapshot;
static int g_running;
static uint64_t g_scan_count;
static lv_timer_t *g_sim_timer;
static plc_ui_back_cb_t g_back_cb;

/*
 * Y4 is not a GPIO of its own: the expansion header reserved RM_IO1 for it,
 * and the only way to make that pin an output is the PWM0_CH1 enable bit.
 * The UI therefore mirrors Y4 onto the PWM enable and never touches pinmux;
 * -1 means "not pushed yet", so the first scan after RUN always syncs.
 */
static int g_y4_applied = -1;

static PlcStorePaths g_store_paths;
static char g_project_name[PLC_PROJECT_NAME_MAX];
static char g_project_name_edit_backup[PLC_PROJECT_NAME_MAX];
static lv_obj_t *g_project_dropdown;
static lv_obj_t *g_project_name_ta;
static lv_obj_t *g_project_keyboard;
static int g_keyboard_for_time;
static char g_project_list[512];

/* The on-screen keyboard is tall enough for the letters, digits, "_" and "-"
 * that a project name may contain. */
#define PROJECT_KEYBOARD_HEIGHT 190
#define PROJECT_NAME_CHARS \
    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-"

static void refresh_all_cells(void);
static void rebuild_canvas(void);
static void update_cursor(void);
static void update_inspector(void);
static void update_monitor(void);
static void stop_plc(void);
static void sync_inputs_to_service(void);
static void refresh_from_snapshot(void);
static void refresh_project_dropdown(void);
static void project_dropdown_open_cb(lv_event_t *event);
static void project_save(void);
static void project_load(void);
static void project_delete(void);
static void project_name_set(const char *name);
static void project_name_refresh_from_ta(void);
static void project_build_from_rungs(PlcProject *project);
static void hide_project_keyboard(void);
static void create_project_keyboard(lv_obj_t *parent);
static void project_smoke_cb(lv_timer_t *timer);
static void time_ta_event_cb(lv_event_t *event);
static void time_input_changed_cb(lv_event_t *event);
static void time_input_finish(int apply);
static void close_time_editor(int apply);
static void update_level_bar(void);
static void dir_step(int dir);
static PlcSlot *slot_at(int rung, uint8_t block, uint8_t branch, uint8_t slot);
static PlcSlot *chain_at(int rung, uint8_t block, uint8_t branch);
static void select_slot(int rung, uint8_t block, uint8_t branch, uint8_t slot,
                        int is_coil);
static PlcDevice default_contact_device(uint16_t *address);
static void cursor_event_cb(lv_event_t *event);
static void canvas_blank_event_cb(lv_event_t *event);
static int create_cell_at(int x, int y);
static void contact_cell_event_cb(lv_event_t *event);
static void coil_cell_event_cb(lv_event_t *event);
static void par_smoke_cb(lv_timer_t *timer);
static void dir_smoke_cb(lv_timer_t *timer);
static void ins_smoke_cb(lv_timer_t *timer);
static void br_smoke_cb(lv_timer_t *timer);
static void render_smoke_cb(lv_timer_t *timer);
static void time_smoke_cb(lv_timer_t *timer);
static void blank_smoke_cb(lv_timer_t *timer);
static void plc_ui_selftest_schedule(void);

static void set_status(const char *fmt, ...)
{
    char text[256];
    va_list args;

    if (g_status_label == NULL) {
        return;
    }
    va_start(args, fmt);
    (void)vsnprintf(text, sizeof(text), fmt, args);
    va_end(args);
    lv_label_set_text(g_status_label, text);
}

static void format_address(PlcDevice device, uint16_t address, char *out,
                           size_t out_size)
{
    if (device == PLC_DEV_M) {
        (void)snprintf(out, out_size, "M%u", (unsigned)address);
    } else if (device == PLC_DEV_T) {
        (void)snprintf(out, out_size, "T%u", (unsigned)address);
    } else {
        (void)snprintf(out, out_size, "%c%o",
                       device == PLC_DEV_X ? 'X' : 'Y',
                       (unsigned)address);
    }
}

/* Read a bit from the latest monitor snapshot. The UI thread never touches
 * the live memory owned by the scan thread. */
static uint8_t snapshot_bit(PlcDevice device, uint16_t address)
{
    switch (device) {
    case PLC_DEV_X:
        return address < PLC_X_COUNT ? g_snapshot.x[address] : 0u;
    case PLC_DEV_Y:
        return address < PLC_Y_COUNT ? g_snapshot.y[address] : 0u;
    case PLC_DEV_M:
        return address < PLC_M_COUNT ? g_snapshot.m[address] : 0u;
    case PLC_DEV_T:
        return address < PLC_T_COUNT ? g_snapshot.t[address] : 0u;
    default:
        return 0u;
    }
}

static lv_obj_t *make_panel(lv_obj_t *parent, int x, int y, int width,
                            int height, uint32_t color, int radius)
{
    lv_obj_t *panel = lv_obj_create(parent);

    lv_obj_remove_style_all(panel);
    lv_obj_set_pos(panel, x, y);
    lv_obj_set_size(panel, width, height);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(panel, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(panel, radius, 0);
    return panel;
}

static lv_obj_t *make_label(lv_obj_t *parent, int x, int y, int width,
                            int height, const char *text,
                            const lv_font_t *font, uint32_t color)
{
    lv_obj_t *label = lv_label_create(parent);

    lv_obj_set_pos(label, x, y);
    lv_obj_set_size(label, width, height);
    lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    return label;
}

static lv_obj_t *make_button(lv_obj_t *parent, int x, int y, int width,
                             int height, const char *text, uint32_t color,
                             lv_event_cb_t callback, void *user_data)
{
    lv_obj_t *button = lv_btn_create(parent);
    lv_obj_t *label;

    lv_obj_remove_style_all(button);
    lv_obj_set_pos(button, x, y);
    lv_obj_set_size(button, width, height);
    lv_obj_set_style_bg_color(button, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(button, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(0x3A4250),
                              LV_STATE_PRESSED);
    lv_obj_set_style_radius(button, 5, 0);
    lv_obj_set_style_border_width(button, 1, 0);
    lv_obj_set_style_border_color(button, lv_color_hex(C_BORDER), 0);
    lv_obj_set_style_pad_all(button, 0, 0);

    label = lv_label_create(button);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(C_TEXT), 0);
    lv_obj_center(label);
    lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, user_data);
    return button;
}

static lv_obj_t *make_cell(lv_obj_t *parent, int x, int y, int width,
                           int height, CellRef *ref, lv_event_cb_t callback,
                           lv_obj_t **type_label, lv_obj_t **addr_label)
{
    lv_obj_t *cell = lv_btn_create(parent);

    lv_obj_remove_style_all(cell);
    lv_obj_set_pos(cell, x, y);
    lv_obj_set_size(cell, width, height);
    lv_obj_set_style_bg_color(cell, lv_color_hex(C_CELL), 0);
    lv_obj_set_style_bg_opa(cell, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(cell, lv_color_hex(0x303640),
                              LV_STATE_PRESSED);
    lv_obj_set_style_radius(cell, 4, 0);
    lv_obj_set_style_border_width(cell, 1, 0);
    lv_obj_set_style_border_color(cell, lv_color_hex(C_BORDER), 0);
    lv_obj_set_style_pad_all(cell, 0, 0);

    *type_label = lv_label_create(cell);
    lv_label_set_text(*type_label, "+");
    lv_obj_set_style_text_font(*type_label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(*type_label, lv_color_hex(C_MUTED), 0);
    lv_obj_align(*type_label, LV_ALIGN_TOP_MID, 0, 1);

    *addr_label = lv_label_create(cell);
    lv_label_set_text(*addr_label, "");
    lv_obj_set_style_text_font(*addr_label, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(*addr_label, lv_color_hex(C_MUTED), 0);
    lv_obj_align(*addr_label, LV_ALIGN_BOTTOM_MID, 0, -1);

    lv_obj_add_event_cb(cell, callback, LV_EVENT_CLICKED, ref);
    return cell;
}

static void build_address_options(void)
{
    unsigned address;
    int i = 0;

    for (address = 0; address < 4; ++address) {
        g_contact_options[i].device = PLC_DEV_X;
        g_contact_options[i].address = (uint16_t)address;
        ++i;
    }
    for (address = 0; address < 5; ++address) {
        g_contact_options[i].device = PLC_DEV_Y;
        g_contact_options[i].address = (uint16_t)address;
        ++i;
    }
    for (address = 0; address < 32; ++address) {
        g_contact_options[i].device = PLC_DEV_M;
        g_contact_options[i].address = (uint16_t)address;
        ++i;
    }
    for (address = 0; address < 32; ++address) {
        g_contact_options[i].device = PLC_DEV_T;
        g_contact_options[i].address = (uint16_t)address;
        ++i;
    }
    g_contact_option_count = i;

    i = 0;
    for (address = 0; address < 5; ++address) {
        g_coil_options[i].device = PLC_DEV_Y;
        g_coil_options[i].address = (uint16_t)address;
        ++i;
    }
    for (address = 0; address < 32; ++address) {
        g_coil_options[i].device = PLC_DEV_M;
        g_coil_options[i].address = (uint16_t)address;
        ++i;
    }
    g_coil_option_count = i;

    i = 0;
    for (address = 0; address < 32; ++address) {
        g_timer_options[i].device = PLC_DEV_T;
        g_timer_options[i].address = (uint16_t)address;
        ++i;
    }
    g_timer_option_count = i;
}

static int option_index(const AddrOption *options, int count,
                        PlcDevice device, uint16_t address)
{
    int i;

    for (i = 0; i < count; ++i) {
        if (options[i].device == device && options[i].address == address) {
            return i;
        }
    }
    return 0;
}

static void build_dropdown_text(const AddrOption *options, int count)
{
    size_t used = 0;
    int i;

    g_dropdown_text[0] = '\0';
    for (i = 0; i < count; ++i) {
        char address[16];
        int written;

        format_address(options[i].device, options[i].address, address,
                       sizeof(address));
        written = snprintf(g_dropdown_text + used,
                           sizeof(g_dropdown_text) - used, "%s%s",
                           i == 0 ? "" : "\n", address);
        if (written < 0 ||
            (size_t)written >= sizeof(g_dropdown_text) - used) {
            g_dropdown_text[sizeof(g_dropdown_text) - 1u] = '\0';
            return;
        }
        used += (size_t)written;
    }
}

static void set_dropdown_selected_for_cell(void)
{
    int index = 0;

    if (g_addr_dropdown == NULL) {
        return;
    }

    g_updating_dropdown = 1;
    if (g_selected_rung < 0) {
        build_dropdown_text(g_contact_options, g_contact_option_count);
        lv_dropdown_set_options(g_addr_dropdown, g_dropdown_text);
        lv_dropdown_set_selected(g_addr_dropdown, 0);
        lv_obj_add_state(g_addr_dropdown, LV_STATE_DISABLED);
        g_updating_dropdown = 0;
        return;
    }

    g_dropdown_is_coil = g_selected_is_coil;
    lv_obj_clear_state(g_addr_dropdown, LV_STATE_DISABLED);
    if (g_selected_is_coil) {
        Rung *rung = &g_rungs[g_selected_rung];
        const AddrOption *options = g_coil_options;
        int count = g_coil_option_count;

        g_dropdown_is_timer = rung->coil == PLC_COIL_TON;
        if (g_dropdown_is_timer) {
            options = g_timer_options;
            count = g_timer_option_count;
        }
        build_dropdown_text(options, count);
        lv_dropdown_set_options(g_addr_dropdown, g_dropdown_text);
        if (rung->coil != PLC_COIL_NONE) {
            index = option_index(options, count,
                                 rung->coil_device, rung->coil_address);
        }
    } else {
        PlcSlot *slot;

        g_dropdown_is_timer = 0;
        slot = slot_at(g_selected_rung, g_selected_block, g_selected_branch,
                       g_selected_slot);
        build_dropdown_text(g_contact_options, g_contact_option_count);
        lv_dropdown_set_options(g_addr_dropdown, g_dropdown_text);
        if (slot != NULL && slot->kind == PLC_SLOT_CONTACT) {
            index = option_index(g_contact_options, g_contact_option_count,
                                 (PlcDevice)slot->device, slot->address);
        }
    }
    lv_dropdown_set_selected(g_addr_dropdown, (uint32_t)index);
    g_updating_dropdown = 0;
}

/* Accept only a plain positive decimal number of milliseconds. */
static int time_text_parse(const char *text, uint32_t *value_out)
{
    unsigned long value = 0ul;
    const char *cursor = text;

    if (cursor == NULL) {
        return 0;
    }
    while (*cursor == ' ') {
        ++cursor;
    }
    if (*cursor == '\0') {
        return 0;
    }
    for (; *cursor != '\0'; ++cursor) {
        if (*cursor < '0' || *cursor > '9') {
            return 0;
        }
        value = value * 10ul + (unsigned long)(*cursor - '0');
        if (value > (unsigned long)TON_TIME_MAX_MS) {
            return 0;
        }
    }
    if (value == 0ul) {
        return 0;
    }
    *value_out = (uint32_t)value;
    return 1;
}

static Rung *selected_timer_rung(void)
{
    if (g_selected_rung < 0 || !g_selected_is_coil) {
        return NULL;
    }
    if (g_rungs[g_selected_rung].coil != PLC_COIL_TON) {
        return NULL;
    }
    return &g_rungs[g_selected_rung];
}

static void set_time_input_for_cell(void)
{
    char text[16];

    if (g_time_ta == NULL) {
        return;
    }

    /* Moving to another cell while the TIME keyboard is open: commit the
     * pending number to the rung it was typed for, then close the editor. */
    if (g_keyboard_for_time && g_time_edit_rung != g_selected_rung) {
        close_time_editor(1);
    }

    if (selected_timer_rung() == NULL) {
        lv_obj_add_flag(g_time_ta, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_clear_flag(g_time_ta, LV_OBJ_FLAG_HIDDEN);

    /* Never overwrite what the user is typing right now. */
    if (g_keyboard_for_time) {
        return;
    }

    (void)snprintf(text, sizeof(text), "%u",
                   (unsigned)g_rungs[g_selected_rung].coil_time_ms);
    g_updating_dropdown = 1;
    lv_textarea_set_text(g_time_ta, text);
    g_updating_dropdown = 0;
}

/* The rung being edited. It is captured when the keyboard opens, so a
 * selection change in the meantime can never redirect the value to another
 * timer. */
static Rung *time_edit_rung(void)
{
    if (g_time_edit_rung < 0 || g_time_edit_rung >= RUNG_COUNT) {
        return NULL;
    }
    if (g_rungs[g_time_edit_rung].coil != PLC_COIL_TON) {
        return NULL;
    }
    return &g_rungs[g_time_edit_rung];
}

/* Mirror every valid keystroke into the model so RUN always uses what is
 * visible in the box. Incomplete input ("", "0") is ignored and the last good
 * value stays in force; the check key reports the error and restores the box. */
static void time_input_changed_cb(lv_event_t *event)
{
    Rung *rung;
    uint32_t value;

    (void)event;
    if (g_updating_dropdown) {
        return;
    }
    rung = time_edit_rung();
    if (rung == NULL) {
        return;
    }
    if (!time_text_parse(lv_textarea_get_text(g_time_ta), &value)) {
        return;
    }
    if (rung->coil_time_ms == value) {
        return;
    }
    if (g_running) {
        stop_plc();
    }
    rung->coil_time_ms = value;
}

/* Called when the shared keyboard closes. `apply` is 0 for CANCEL. */
static void time_input_finish(int apply)
{
    Rung *rung = time_edit_rung();
    uint32_t value;
    char text[16];

    if (rung == NULL || g_time_ta == NULL) {
        g_time_edit_rung = -1;
        return;
    }
    if (!apply) {
        rung->coil_time_ms = g_time_edit_backup;
    } else if (!time_text_parse(lv_textarea_get_text(g_time_ta), &value)) {
        set_status("TON time must be 1-%lu ms", (unsigned long)TON_TIME_MAX_MS);
    } else {
        if (rung->coil_time_ms != value) {
            if (g_running) {
                stop_plc();
            }
            rung->coil_time_ms = value;
        }
        set_status("TON time set to %u ms", (unsigned)rung->coil_time_ms);
    }

    (void)snprintf(text, sizeof(text), "%u", (unsigned)rung->coil_time_ms);
    g_updating_dropdown = 1;
    lv_textarea_set_text(g_time_ta, text);
    g_updating_dropdown = 0;
    g_time_edit_rung = -1;
}

/* ---------- slot addressing ---------- */

static PlcSlot *slot_at(int rung, uint8_t block, uint8_t branch, uint8_t slot)
{
    Rung *r;

    if (rung < 0 || rung >= RUNG_COUNT || slot >= CONTACT_COLS) {
        return NULL;
    }
    r = &g_rungs[rung];
    if (block == PLC_NO_BLOCK) {
        return &r->chain[slot];
    }
    if (block >= PLC_MODEL_BLOCKS || !r->blocks[block].used ||
        branch >= BRANCH_COUNT) {
        return NULL;
    }
    return &r->blocks[block].branches[branch][slot];
}

static PlcSlot *chain_at(int rung, uint8_t block, uint8_t branch)
{
    Rung *r;

    if (rung < 0 || rung >= RUNG_COUNT) {
        return NULL;
    }
    r = &g_rungs[rung];
    if (block == PLC_NO_BLOCK) {
        return r->chain;
    }
    if (block >= PLC_MODEL_BLOCKS || !r->blocks[block].used ||
        branch >= BRANCH_COUNT) {
        return NULL;
    }
    return r->blocks[block].branches[branch];
}

static PlcSlot *selected_slot_ptr(void)
{
    if (g_selected_rung < 0 || g_selected_is_coil) {
        return NULL;
    }
    return slot_at(g_selected_rung, g_selected_block, g_selected_branch,
                   g_selected_slot);
}

/* Root block detection that never mutates the rung: the root block is the
 * only block in the rung chain. */
static int rung_root_index(const Rung *rung)
{
    int column;

    if (rung->chain[0].kind != PLC_SLOT_BLOCK ||
        rung->chain[0].block >= PLC_MODEL_BLOCKS ||
        !rung->blocks[rung->chain[0].block].used) {
        return -1;
    }
    for (column = 1; column < CONTACT_COLS; ++column) {
        if (rung->chain[column].kind != PLC_SLOT_EMPTY) {
            return -1;
        }
    }
    return (int)rung->chain[0].block;
}

static const PlcLayoutBlock *find_layout_block(const PlcLayout *layout,
                                               uint8_t block)
{
    int i;

    for (i = 0; i < (int)layout->block_count; ++i) {
        if (layout->blocks[i].block == block) {
            return &layout->blocks[i];
        }
    }
    return NULL;
}

static int chain_empty(int rung, uint8_t block, uint8_t branch)
{
    PlcSlot *slots = chain_at(rung, block, branch);
    int i;

    if (slots == NULL) {
        return 1;
    }
    for (i = 0; i < CONTACT_COLS; ++i) {
        if (slots[i].kind != PLC_SLOT_EMPTY) {
            return 0;
        }
    }
    return 1;
}

/* Width of a chain in layout columns. Empty slots take no space, exactly as
 * plc_layout.c lays them out. */
static int chain_width(int rung, uint8_t block, uint8_t branch)
{
    PlcSlot *slots = chain_at(rung, block, branch);
    int width = 0;
    int i;

    if (slots == NULL) {
        return 0;
    }
    for (i = 0; i < CONTACT_COLS; ++i) {
        if (slots[i].kind == PLC_SLOT_CONTACT) {
            ++width;
        } else if (slots[i].kind == PLC_SLOT_BLOCK) {
            const PlcLayoutBlock *entry =
                find_layout_block(&g_layouts[rung], slots[i].block);

            if (entry != NULL) {
                width += entry->width;
            }
        }
    }
    return width;
}

static int chain_start(int rung, uint8_t block, uint8_t branch, int *row,
                       int *col)
{
    const PlcLayoutBlock *entry;

    if (block == PLC_NO_BLOCK) {
        *row = 0;
        *col = 0;
        return 1;
    }
    entry = find_layout_block(&g_layouts[rung], block);
    if (entry == NULL) {
        return 0;
    }
    *row = entry->branch_row[branch];
    *col = entry->col;
    return 1;
}

static int slot_selected(int rung, uint8_t block, uint8_t branch,
                         uint8_t slot)
{
    return g_selected_rung == rung && !g_selected_is_coil &&
           g_selected_block == block && g_selected_branch == branch &&
           g_selected_slot == slot;
}

/* ---------- inspector ---------- */

static void update_inspector_labels(void)
{
    char text[96];

    if (g_sel_label == NULL) {
        return;
    }

    if (g_selected_rung < 0) {
        lv_label_set_text(g_sel_label, "No cell selected");
        lv_label_set_text(g_kind_label, "Tap a ladder cell");
        return;
    }
    if (g_selected_is_coil) {
        Rung *rung = &g_rungs[g_selected_rung];

        (void)snprintf(text, sizeof(text), "Rung %d / Output",
                       g_selected_rung + 1);
        lv_label_set_text(g_sel_label, text);
        switch (rung->coil) {
        case PLC_COIL_OUT:
            lv_label_set_text(g_kind_label, "Normal coil (OUT)");
            break;
        case PLC_COIL_SET:
            lv_label_set_text(g_kind_label, "Set coil (SET)");
            break;
        case PLC_COIL_RST:
            lv_label_set_text(g_kind_label, "Reset coil (RST)");
            break;
        case PLC_COIL_TON:
            lv_label_set_text(g_kind_label, "On-delay timer (TON)");
            break;
        default:
            lv_label_set_text(g_kind_label, "Empty output");
            break;
        }
        return;
    }

    {
        const Rung *rung = &g_rungs[g_selected_rung];
        int root = rung_root_index(rung);
        PlcSlot *slot = selected_slot_ptr();

        if (g_selected_block == PLC_NO_BLOCK) {
            (void)snprintf(text, sizeof(text), "Rung %d / chain / slot %d",
                           g_selected_rung + 1, g_selected_slot + 1);
        } else if (root >= 0 && g_selected_block == (uint8_t)root) {
            (void)snprintf(text, sizeof(text), "Rung %d / %c row / slot %d",
                           g_selected_rung + 1,
                           g_selected_branch == 0 ? 'A' : 'B',
                           g_selected_slot + 1);
        } else {
            (void)snprintf(text, sizeof(text),
                           "Rung %d / block %u%c / slot %d",
                           g_selected_rung + 1,
                           (unsigned)g_selected_block + 1u,
                           g_selected_branch == 0 ? 'A' : 'B',
                           g_selected_slot + 1);
        }
        lv_label_set_text(g_sel_label, text);

        if (slot == NULL || slot->kind == PLC_SLOT_EMPTY) {
            lv_label_set_text(g_kind_label,
                              "Empty slot - press NEXT to add, BRANCH to split");
        } else if (slot->kind == PLC_SLOT_BLOCK) {
            lv_label_set_text(g_kind_label,
                              "Parallel block - its branches are drawn below");
        } else {
            switch (slot->type) {
            case PLC_CONTACT_NO:
                lv_label_set_text(g_kind_label, "Normally open contact");
                break;
            case PLC_CONTACT_NC:
                lv_label_set_text(g_kind_label, "Normally closed contact");
                break;
            default:
                lv_label_set_text(g_kind_label, "Empty slot");
                break;
            }
        }
    }
}

static void update_inspector(void)
{
    update_inspector_labels();
    set_dropdown_selected_for_cell();
    set_time_input_for_cell();
}

/* ---------- cell painting ---------- */

static void contact_visual(int rung, int index)
{
    const PlcLayoutCell *layout_cell = &g_layouts[rung].cells[index];
    PlcSlot *slot = slot_at(rung, layout_cell->block, layout_cell->branch,
                            layout_cell->slot);
    lv_obj_t *obj = g_cell_objs[rung][index];
    lv_obj_t *type_label = g_cell_type_labels[rung][index];
    lv_obj_t *addr_label = g_cell_addr_labels[rung][index];
    char address[16];
    uint8_t bit;
    int conducting;
    uint32_t text_color = C_TEXT;
    uint32_t bg_color = C_CELL;

    if (slot == NULL || slot->kind != PLC_SLOT_CONTACT) {
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
        return;
    }

    lv_label_set_text(type_label,
                      slot->type == PLC_CONTACT_NO ? "| |" : "|/|");
    format_address((PlcDevice)slot->device, slot->address, address,
                   sizeof(address));
    lv_label_set_text(addr_label, address);

    bit = snapshot_bit((PlcDevice)slot->device, slot->address);
    conducting = slot->type == PLC_CONTACT_NO ? bit != 0u : bit == 0u;
    if (g_running) {
        text_color = conducting ? C_GREEN : C_TEXT;
        if (conducting) {
            bg_color = C_CELL_ACTIVE;
        }
    }

    lv_obj_set_style_bg_color(obj, lv_color_hex(bg_color), 0);
    lv_obj_set_style_text_color(type_label, lv_color_hex(text_color), 0);
    lv_obj_set_style_text_color(addr_label, lv_color_hex(text_color), 0);

    if (slot_selected(rung, layout_cell->block, layout_cell->branch,
                      layout_cell->slot)) {
        lv_obj_set_style_border_width(obj, 2, 0);
        lv_obj_set_style_border_color(obj, lv_color_hex(C_ORANGE), 0);
    } else {
        lv_obj_set_style_border_width(obj, 1, 0);
        lv_obj_set_style_border_color(obj, lv_color_hex(C_BORDER), 0);
    }
}

/* Empty chains keep one clickable insertion point so row B of a new rung (or
 * a new branch) can be selected before it has any contact. */
static void placeholder_visual(int rung, int index)
{
    CellRef *ref = &g_cell_refs[rung][index];
    lv_obj_t *obj = g_cell_objs[rung][index];
    char tag[4];

    (void)snprintf(tag, sizeof(tag), "%c",
                   ref->block == PLC_NO_BLOCK ? 'C' :
                   ref->branch == 0 ? 'A' : 'B');
    lv_label_set_text(g_cell_type_labels[rung][index], "+");
    lv_label_set_text(g_cell_addr_labels[rung][index], tag);
    lv_obj_set_style_bg_color(obj, lv_color_hex(C_CELL), 0);
    lv_obj_set_style_text_color(g_cell_type_labels[rung][index],
                                lv_color_hex(C_MUTED), 0);
    lv_obj_set_style_text_color(g_cell_addr_labels[rung][index],
                                lv_color_hex(C_MUTED), 0);
    if (slot_selected(rung, ref->block, ref->branch, ref->slot)) {
        lv_obj_set_style_border_width(obj, 2, 0);
        lv_obj_set_style_border_color(obj, lv_color_hex(C_ORANGE), 0);
    } else {
        lv_obj_set_style_border_width(obj, 1, 0);
        lv_obj_set_style_border_color(obj, lv_color_hex(C_BORDER), 0);
    }
}

/* ---------- logic state ---------- */

/* ---------- output state ---------- */

/*
 * The coil must show the real output image, not a re-computation of the
 * ladder. The old code walked the tree with its own AND/OR rules; an empty
 * parallel branch counted as conducting there and lit Y0 green even though
 * the compiled program and the monitor kept Y0 at 0. Reading the snapshot is
 * both simpler and authoritative for OUT / SET / RST / TON.
 */
static int coil_output_bit(const Rung *rung)
{
    if (rung->coil == PLC_COIL_NONE) {
        return 0;
    }
    return snapshot_bit(rung->coil_device, rung->coil_address) != 0u;
}

typedef enum {
    TIMER_COIL_ARMED = 0, /* stopped, or RUN with a false rung: full preset */
    TIMER_COIL_COUNTING,
    TIMER_COIL_DONE
} TimerCoilState;

/*
 * Remaining time of a TON coil, read from the monitor snapshot.
 *
 * The countdown is published by the scan thread (plc_snapshot.timers); the UI
 * never reads the live runtime. When the timer is not counting, the full
 * preset is shown, which is also what the user just typed in the inspector.
 */
static TimerCoilState timer_coil_state(const Rung *rung, uint32_t *remaining_ms)
{
    uint32_t preset;

    *remaining_ms = rung->coil_time_ms;
    if (rung->coil_address >= PLC_T_COUNT || !g_running) {
        return TIMER_COIL_ARMED;
    }
    {
        const PlcTimerSnapshot *timer = &g_snapshot.timers[rung->coil_address];

        if (timer->preset_ms != 0u) {
            preset = timer->preset_ms;
        } else {
            preset = rung->coil_time_ms;
        }
        if (timer->done) {
            *remaining_ms = 0u;
            return TIMER_COIL_DONE;
        }
        if (timer->started && timer->et_ms < preset) {
            *remaining_ms = preset - timer->et_ms;
            return TIMER_COIL_COUNTING;
        }
    }
    return TIMER_COIL_ARMED;
}

static void coil_visual(int rung_index)
{
    Rung *rung = &g_rungs[rung_index];
    lv_obj_t *obj = g_coil_cells[rung_index];
    lv_obj_t *type_label = g_coil_type_labels[rung_index];
    lv_obj_t *addr_label = g_coil_addr_labels[rung_index];
    char address[16];
    uint32_t text_color = C_MUTED;
    uint32_t bg_color = C_CELL;
    uint32_t type_color = text_color;
    int output_on = coil_output_bit(rung);

    if (rung->coil == PLC_COIL_NONE) {
        lv_label_set_text(type_label, "+");
        lv_label_set_text(addr_label, "");
    } else {
        switch (rung->coil) {
        case PLC_COIL_OUT:
            lv_label_set_text(type_label, "( )");
            break;
        case PLC_COIL_SET:
            lv_label_set_text(type_label, "(S)");
            break;
        case PLC_COIL_RST:
            lv_label_set_text(type_label, "(R)");
            break;
        case PLC_COIL_TON:
            lv_label_set_text(type_label, "(T)");
            break;
        default:
            lv_label_set_text(type_label, "+");
            break;
        }
        format_address(rung->coil_device, rung->coil_address, address,
                       sizeof(address));
        lv_label_set_text(addr_label, address);
        text_color = C_COIL;
        type_color = C_COIL;
        if (g_running && output_on) {
            text_color = C_GREEN;
            type_color = C_GREEN;
            bg_color = C_CELL_ACTIVE;
        }
        /* A TON coil shows its remaining time under the address, so the
         * countdown is visible while the rung is still true. */
        if (rung->coil == PLC_COIL_TON && rung->coil_device == PLC_DEV_T) {
            uint32_t remaining_ms;
            TimerCoilState state = timer_coil_state(rung, &remaining_ms);

            (void)snprintf(address, sizeof(address), "%s %lu", address,
                           (unsigned long)remaining_ms);
            lv_label_set_text(addr_label, address);
            if (state == TIMER_COIL_DONE) {
                text_color = C_GREEN;
                type_color = C_GREEN;
                bg_color = C_CELL_ACTIVE;
            } else if (state == TIMER_COIL_COUNTING) {
                text_color = C_ORANGE;
                type_color = C_GREEN;
            }
        }
    }

    lv_obj_set_style_bg_color(obj, lv_color_hex(bg_color), 0);
    lv_obj_set_style_text_color(type_label, lv_color_hex(type_color), 0);
    lv_obj_set_style_text_color(addr_label, lv_color_hex(text_color), 0);

    if (g_selected_rung == rung_index && g_selected_is_coil) {
        lv_obj_set_style_border_width(obj, 2, 0);
        lv_obj_set_style_border_color(obj, lv_color_hex(C_ORANGE), 0);
    } else {
        lv_obj_set_style_border_width(obj, 1, 0);
        lv_obj_set_style_border_color(obj, lv_color_hex(C_BORDER), 0);
    }
}

/* ---------- canvas construction ---------- */

static void make_wire(lv_obj_t *parent, int x, int y, int width, int height,
                      uint32_t color)
{
    if (width <= 0 || height <= 0) {
        return;
    }
    (void)make_panel(parent, x, y, width, height, color, 0);
}

static void add_placeholder(int rung, uint8_t block, uint8_t branch,
                            uint8_t row, uint8_t col)
{
    int index = g_cell_count[rung];
    CellRef *ref;

    if (index >= PLC_LAYOUT_MAX_CELLS) {
        return;
    }
    ref = &g_cell_refs[rung][index];
    ref->rung = (uint8_t)rung;
    ref->block = block;
    ref->branch = branch;
    ref->slot = 0;
    ref->is_coil = 0;
    g_cell_objs[rung][index] = make_cell(
        g_canvas_content, CELL_X(col), g_rung_y[rung] + row * ROW_H + 1,
        CELL_W, CELL_H, ref, contact_cell_event_cb,
        &g_cell_type_labels[rung][index],
        &g_cell_addr_labels[rung][index]);
    g_cell_count[rung] = index + 1;
}

/* Rebuild every rung from plc_layout. Rungs are stacked with their real
 * height, so a nested branch pushes the following rungs down instead of
 * drawing over them. */
static void rebuild_canvas(void)
{
    int rung;
    int y = RUNG_TOP;
    int content_h;

    if (g_canvas_content == NULL) {
        return;
    }
    lv_obj_clean(g_canvas_content);
    g_cursor_cell = NULL;

    for (rung = 0; rung < RUNG_COUNT; ++rung) {
        int rows;

        (void)plc_layout_rung(&g_rungs[rung], &g_layouts[rung]);
        rows = g_layouts[rung].rows;
        if (rows < 1) {
            rows = 1;
        }
        g_rung_y[rung] = y;
        y += rows * ROW_H + RUNG_GAP;
    }
    content_h = y + 4;
    lv_obj_set_height(g_canvas_content, content_h);

    /* Power rails run the full height, so rung boundaries stay readable. */
    make_wire(g_canvas_content, BOUND_X(0), RUNG_TOP, 2,
              content_h - RUNG_TOP - 2, 0x3E6348);
    make_wire(g_canvas_content, 626, RUNG_TOP, 2, content_h - RUNG_TOP - 2,
              0x3E6348);

    for (rung = 0; rung < RUNG_COUNT; ++rung) {
        PlcLayout *layout = &g_layouts[rung];
        int gy = g_rung_y[rung];
        int rows = layout->rows;
        int i;
        int end_col;

        if (rows < 1) {
            rows = 1;
        }
        {
            char label[8];

            (void)snprintf(label, sizeof(label), "%d", rung + 1);
            (void)make_label(g_canvas_content, 2, gy + 2, 30, 18, label,
                             &lv_font_montserrat_12, C_MUTED);
        }

        for (i = 0; i < (int)layout->hwire_count; ++i) {
            const PlcLayoutHWire *wire = &layout->hwires[i];

            make_wire(g_canvas_content, BOUND_X(wire->col),
                      gy + wire->row * ROW_H + ROW_H / 2 - 1,
                      BOUND_X(wire->col + wire->length) - BOUND_X(wire->col),
                      2, 0x2D3B32);
        }
        for (i = 0; i < (int)layout->vwire_count; ++i) {
            const PlcLayoutVWire *wire = &layout->vwires[i];

            make_wire(g_canvas_content, BOUND_X(wire->col),
                      gy + wire->row * ROW_H + ROW_H / 2, 2,
                      (wire->length - 1u) * ROW_H, 0x2D3B32);
        }
        /* A shorter branch must still reach the block's right rail, otherwise
         * its row stops in mid-air and looks disconnected from the coil. */
        for (i = 0; i < (int)layout->block_count; ++i) {
            const PlcLayoutBlock *entry = &layout->blocks[i];
            int branch;

            for (branch = 0; branch < BRANCH_COUNT; ++branch) {
                int from;
                int to;

                if (entry->branch_width[branch] == 0u ||
                    entry->branch_width[branch] >= entry->width) {
                    continue;
                }
                from = BOUND_X(entry->col + entry->branch_width[branch]);
                to = BOUND_X(entry->col + entry->width);
                make_wire(g_canvas_content, from,
                          gy + entry->branch_row[branch] * ROW_H +
                              ROW_H / 2 - 1,
                          to - from, 2, 0x2D3B32);
            }
        }

        /* Coil sits after the widest column of the rung, on the top row. */
        end_col = layout->cols;
        if (end_col > CONTACT_COLS) {
            end_col = CONTACT_COLS;
        }
        make_wire(g_canvas_content, BOUND_X(end_col),
                  gy + ROW_H / 2 - 1, COIL_X - BOUND_X(end_col), 2,
                  0x2D3B32);
        make_wire(g_canvas_content, COIL_X + COIL_W, gy + ROW_H / 2 - 1,
                  626 - (COIL_X + COIL_W), 2, 0x2D3B32);

        g_coil_refs[rung].rung = (uint8_t)rung;
        g_coil_refs[rung].block = PLC_NO_BLOCK;
        g_coil_refs[rung].branch = 0;
        g_coil_refs[rung].slot = 0;
        g_coil_refs[rung].is_coil = 1;
        g_coil_cells[rung] = make_cell(
            g_canvas_content, COIL_X, gy + 1, COIL_W, CELL_H,
            &g_coil_refs[rung], coil_cell_event_cb,
            &g_coil_type_labels[rung], &g_coil_addr_labels[rung]);

        g_real_cell_count[rung] = layout->cell_count;
        g_cell_count[rung] = 0;
        for (i = 0; i < (int)layout->cell_count; ++i) {
            const PlcLayoutCell *cell = &layout->cells[i];
            CellRef *ref = &g_cell_refs[rung][i];

            ref->rung = (uint8_t)rung;
            ref->block = cell->block;
            ref->branch = cell->branch;
            ref->slot = cell->slot;
            ref->is_coil = 0;
            g_cell_objs[rung][i] = make_cell(
                g_canvas_content, CELL_X(cell->col),
                gy + cell->row * ROW_H + 1, CELL_W, CELL_H, ref,
                contact_cell_event_cb, &g_cell_type_labels[rung][i],
                &g_cell_addr_labels[rung][i]);
            g_cell_count[rung] = i + 1;
        }

        /* Clickable insertion points: empty root rows first, then empty
         * branches of every nested block. */
        {
            int root = rung_root_index(&g_rungs[rung]);

            if (root >= 0) {
                const PlcLayoutBlock *entry =
                    find_layout_block(layout, (uint8_t)root);
                int branch;

                if (entry != NULL) {
                    for (branch = 0; branch < BRANCH_COUNT; ++branch) {
                        if (chain_empty(rung, (uint8_t)root,
                                        (uint8_t)branch)) {
                            add_placeholder(rung, (uint8_t)root,
                                            (uint8_t)branch,
                                            entry->branch_row[branch],
                                            entry->col);
                        }
                    }
                }
            } else if (chain_empty(rung, PLC_NO_BLOCK, 0)) {
                add_placeholder(rung, PLC_NO_BLOCK, 0, 0, 0);
            }
        }
        {
            uint8_t block;

            for (block = 0; block < PLC_MODEL_BLOCKS; ++block) {
                const PlcLayoutBlock *entry;
                int branch;

                if (!g_rungs[rung].blocks[block].used ||
                    block == (uint8_t)rung_root_index(&g_rungs[rung])) {
                    continue;
                }
                entry = find_layout_block(layout, block);
                if (entry == NULL) {
                    continue;
                }
                for (branch = 0; branch < BRANCH_COUNT; ++branch) {
                    if (chain_empty(rung, block, (uint8_t)branch)) {
                        add_placeholder(rung, block, (uint8_t)branch,
                                        entry->branch_row[branch],
                                        entry->col);
                    }
                }
            }
        }
    }

    g_cursor_cell = make_cell(
        g_canvas_content, CELL_X(0), RUNG_TOP, CELL_W, CELL_H,
        &g_cursor_ref, cursor_event_cb, &g_cursor_type_label,
        &g_cursor_addr_label);
    lv_obj_set_style_bg_color(g_cursor_cell, lv_color_hex(C_CANVAS), 0);
    lv_obj_set_style_border_width(g_cursor_cell, 2, 0);
    lv_obj_set_style_border_color(g_cursor_cell, lv_color_hex(C_ORANGE), 0);
    lv_label_set_text(g_cursor_type_label, "+");
    lv_obj_set_style_text_color(g_cursor_type_label,
                                lv_color_hex(C_ORANGE), 0);
    lv_obj_add_flag(g_cursor_cell, LV_OBJ_FLAG_HIDDEN);

    refresh_all_cells();
}

/* Move the one cursor cell to the selected empty slot. A chain with no
 * contacts already has a placeholder, so no second ghost is drawn there. */
static void update_cursor(void)
{
    PlcSlot *slot;
    int row;
    int col;
    int width;

    if (g_cursor_cell == NULL) {
        return;
    }
    if (g_selected_rung < 0 || g_selected_is_coil) {
        lv_obj_add_flag(g_cursor_cell, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    slot = selected_slot_ptr();
    if (slot == NULL || slot->kind != PLC_SLOT_EMPTY) {
        lv_obj_add_flag(g_cursor_cell, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    if (!chain_start(g_selected_rung, g_selected_block, g_selected_branch,
                     &row, &col)) {
        lv_obj_add_flag(g_cursor_cell, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    width = chain_width(g_selected_rung, g_selected_block, g_selected_branch);
    if (width == 0) {
        lv_obj_add_flag(g_cursor_cell, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    col += width;
    if (col >= CONTACT_COLS || row >= PLC_LAYOUT_MAX_ROWS ||
        width >= CONTACT_COLS) {
        lv_obj_add_flag(g_cursor_cell, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    g_cursor_ref.rung = (uint8_t)g_selected_rung;
    g_cursor_ref.block = g_selected_block;
    g_cursor_ref.branch = g_selected_branch;
    g_cursor_ref.slot = g_selected_slot;
    g_cursor_ref.is_coil = 0;
    lv_obj_set_pos(g_cursor_cell, CELL_X(col),
                   g_rung_y[g_selected_rung] + row * ROW_H + 1);
    lv_obj_set_size(g_cursor_cell, CELL_W, CELL_H);
    lv_obj_clear_flag(g_cursor_cell, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(g_cursor_cell);
}

/* ---------- blank-area click ---------- */

/*
 * Clicking an area without a cell should still let the user add one. The
 * layout only draws real elements, so a blank area is not a widget; map the
 * touch point back to the rung/row/chain and append a NO contact to the next
 * free slot of that chain.
 */
typedef struct {
    uint8_t block;
    uint8_t branch;
    int start;
    int width;
    int is_parent;
} RowChain;

static int row_chains(int rung, int row, RowChain *out, int max)
{
    const PlcLayout *layout = &g_layouts[rung];
    int count = 0;
    uint8_t block;

    if (row == 0 && count < max) {
        out[count].block = PLC_NO_BLOCK;
        out[count].branch = 0;
        out[count].start = 0;
        out[count].width = layout->cols;
        out[count].is_parent = 1;
        ++count;
    }
    for (block = 0; block < PLC_MODEL_BLOCKS; ++block) {
        const PlcLayoutBlock *entry;
        int branch;

        if (!g_rungs[rung].blocks[block].used) {
            continue;
        }
        entry = find_layout_block(layout, block);
        if (entry == NULL) {
            continue;
        }
        for (branch = 0; branch < BRANCH_COUNT; ++branch) {
            if (entry->branch_row[branch] != row || count >= max) {
                continue;
            }
            out[count].block = block;
            out[count].branch = (uint8_t)branch;
            out[count].start = entry->col;
            out[count].width = entry->branch_width[branch];
            out[count].is_parent = 0;
            ++count;
        }
    }
    return count;
}

/* Find the chain a blank point belongs to. Returns 1 and sets block/branch. */
static int blank_chain_at(int rung, int row, int col, uint8_t *block,
                          uint8_t *branch)
{
    RowChain cands[1 + 2 * (int)PLC_MODEL_BLOCKS];
    int count = row_chains(rung, row, cands, (int)(sizeof(cands) /
                                                   sizeof(cands[0])));
    int best = -1;
    int i;

    /* Inside a branch: pick the deepest chain that really contains the
     * column. A click in the middle of a nested branch must go there, not to
     * the outer row. */
    for (i = 0; i < count; ++i) {
        const RowChain *c = &cands[i];
        int contains;

        if (col < c->start) {
            continue;
        }
        contains = c->width == 0 ? (col == c->start) : (col < c->start + c->width);
        if (!contains) {
            continue;
        }
        if (best < 0 || c->start > cands[best].start ||
            (c->start == cands[best].start &&
             (cands[best].is_parent && !c->is_parent)) ||
            (c->start == cands[best].start && c->is_parent == cands[best].is_parent &&
             c->width < cands[best].width)) {
            best = i;
        }
    }
    if (best >= 0) {
        *block = cands[best].block;
        *branch = cands[best].branch;
        return 1;
    }

    /* Beyond every branch on the top row: a contact there is in series after
     * the whole parallel group. On lower rows the row itself owns the blank. */
    if (row == 0 && g_layouts[rung].cols > 0) {
        *block = PLC_NO_BLOCK;
        *branch = 0;
        return 1;
    }
    best = -1;
    for (i = 0; i < count; ++i) {
        const RowChain *c = &cands[i];

        if (c->is_parent || col < c->start) {
            continue;
        }
        if (best < 0 || c->start < cands[best].start ||
            (c->start == cands[best].start &&
             c->width > cands[best].width)) {
            best = i;
        }
    }
    if (best >= 0) {
        *block = cands[best].block;
        *branch = cands[best].branch;
        return 1;
    }
    return 0;
}

/* x/y are relative to g_canvas_content (scroll already applied). */
static int create_cell_at(int x, int y)
{
    int rung = -1;
    int row;
    int col;
    uint8_t block;
    uint8_t branch;
    PlcSlot *slots;
    int index;

    for (rung = 0; rung < RUNG_COUNT; ++rung) {
        int rows = g_layouts[rung].rows;

        if (rows < 1) {
            rows = 1;
        }
        if (y >= g_rung_y[rung] &&
            y < g_rung_y[rung] + rows * ROW_H) {
            break;
        }
    }
    if (rung >= RUNG_COUNT) {
        return 0;
    }
    row = (y - g_rung_y[rung]) / ROW_H;
    col = (x - CELL_X(0) + 67 / 2) / 67;
    if (col < 0) {
        col = 0;
    }
    if (col >= CONTACT_COLS) {
        col = CONTACT_COLS - 1;
    }
    if (!blank_chain_at(rung, row, col, &block, &branch)) {
        return 0;
    }
    slots = chain_at(rung, block, branch);
    if (slots == NULL) {
        return 0;
    }
    for (index = 0; index < CONTACT_COLS; ++index) {
        if (slots[index].kind == PLC_SLOT_EMPTY) {
            break;
        }
    }
    if (index >= CONTACT_COLS) {
        set_status("This branch is full; delete something first");
        return 0;
    }
    if (g_running) {
        stop_plc();
    }
    slots[index].kind = PLC_SLOT_CONTACT;
    slots[index].type = PLC_CONTACT_NO;
    slots[index].device = default_contact_device(&slots[index].address);
    rebuild_canvas();
    select_slot(rung, block, branch, (uint8_t)index, 0);
    set_status("Added a cell at rung %d / slot %d", rung + 1, index + 1);
    return 1;
}

static void canvas_blank_event_cb(lv_event_t *event)
{
    lv_indev_t *indev = lv_indev_active();
    lv_point_t point;
    lv_area_t area;

    (void)event;
    if (indev == NULL || g_canvas_content == NULL) {
        return;
    }
    lv_indev_get_point(indev, &point);
    lv_obj_get_coords(g_canvas_content, &area);
    (void)create_cell_at(point.x - area.x1, point.y - area.y1);
}

static void refresh_all_cells(void)
{
    int rung;
    int index;

    for (rung = 0; rung < RUNG_COUNT; ++rung) {
        for (index = 0; index < g_real_cell_count[rung]; ++index) {
            contact_visual(rung, index);
        }
        for (index = g_real_cell_count[rung]; index < g_cell_count[rung];
             ++index) {
            placeholder_visual(rung, index);
        }
        coil_visual(rung);
    }
    update_cursor();
    update_level_bar();
}

static void update_monitor(void)
{
    char text[320];
    int written;
    int i;

    if (g_monitor_label == NULL) {
        return;
    }

    written = snprintf(text, sizeof(text), "X: ");
    for (i = 0; i < 4; ++i) {
        written += snprintf(text + written, sizeof(text) - (size_t)written,
                            "%u ", (unsigned)g_snapshot.x[i]);
    }
    written += snprintf(text + written, sizeof(text) - (size_t)written,
                        "\nY: ");
    for (i = 0; i < 5; ++i) {
        written += snprintf(text + written, sizeof(text) - (size_t)written,
                            "%u ", (unsigned)g_snapshot.y[i]);
    }
    written += snprintf(text + written, sizeof(text) - (size_t)written,
                        "\nM0-7:  ");
    for (i = 0; i < 8; ++i) {
        written += snprintf(text + written, sizeof(text) - (size_t)written,
                            "%u", (unsigned)g_snapshot.m[i]);
    }
    written += snprintf(text + written, sizeof(text) - (size_t)written,
                        "\nM8-15: ");
    for (i = 8; i < 16; ++i) {
        written += snprintf(text + written, sizeof(text) - (size_t)written,
                            "%u", (unsigned)g_snapshot.m[i]);
    }
    written += snprintf(text + written, sizeof(text) - (size_t)written,
                        "\nT0-3: ");
    for (i = 0; i < 4; ++i) {
        written += snprintf(text + written, sizeof(text) - (size_t)written,
                            "%u", (unsigned)g_snapshot.t[i]);
    }
    lv_label_set_text(g_monitor_label, text);

    if (g_scan_label != NULL) {
        char scan[64];
        (void)snprintf(scan, sizeof(scan), "SCAN %llu  |  20 ms thread",
                       (unsigned long long)g_scan_count);
        lv_label_set_text(g_scan_label, scan);
    }
}

static void set_run_button(int running)
{
    if (g_run_button == NULL) {
        return;
    }
    lv_obj_set_style_bg_color(g_run_button,
                              lv_color_hex(running ? C_RED : 0x238A4B), 0);
    lv_label_set_text(g_run_label, running ? "STOP" : "RUN");
}

static void sync_inputs_to_service(void)
{
    uint8_t x[4];
    int i;

    for (i = 0; i < 4; ++i) {
        x[i] = lv_obj_has_state(g_input_switches[i], LV_STATE_CHECKED) ?
                   1u : 0u;
    }
    if (g_service != NULL) {
        plc_service_set_inputs(g_service, x, sizeof(x));
    }
}

/* Copy the latest monitor snapshot into the UI state and repaint. The caller
 * decides the running state; this only mirrors the snapshot contents. */
static void refresh_from_snapshot(void)
{
    if (g_service == NULL) {
        return;
    }
    plc_service_get_snapshot(g_service, &g_snapshot);
    g_scan_count = g_snapshot.scan_count;
    refresh_all_cells();
    update_monitor();
}

/* ---------- real GPIO I/O binding ---------- */

#define PLC_IO_DEFAULT_DIR "/userdata/plc"

/* Load <PLC_IO_DIR>/io_map.json. Returns 0 on success. */
static int load_io_map(PlcIoMap *map)
{
    char path[256];
    char buffer[PLC_IO_JSON_BUFFER_SIZE];
    const char *dir = getenv("PLC_IO_DIR");
    PlcDiagnostic diag;
    FILE *fp;
    size_t got;

    if (dir == NULL || dir[0] == '\0') {
        dir = PLC_IO_DEFAULT_DIR;
    }
    (void)snprintf(path, sizeof(path), "%s/io_map.json", dir);
    fp = fopen(path, "r");
    if (fp == NULL) {
        return -1;
    }
    got = fread(buffer, 1u, sizeof(buffer) - 1u, fp);
    fclose(fp);
    buffer[got] = '\0';
    plc_io_map_init(map);
    return plc_io_map_from_json(map, buffer, &diag) == PLC_OK ? 0 : -1;
}

/* Release the driver. Safe to call when nothing is bound. clear_io() takes
 * the service lock, so the scan thread can no longer reach the driver before
 * we free it.
 *
 * Slots marked `hold` keep their line claimed and stay at the safe level
 * clear_io() just wrote; only the rest are released. That keeps an inverted
 * output from floating high — which its external circuit reads as "on" — when
 * the ladder stops. */
static void unbind_hardware_io(void)
{
    if (g_service != NULL) {
        plc_service_clear_io(g_service);
    }
    g_io_bound = 0;
    if (g_gpiod != NULL) {
        PlcIoMap map;

        if (g_service != NULL && load_io_map(&map) == 0) {
            plc_io_gpiod_release_unheld(g_gpiod, &map);
        } else {
            plc_io_gpiod_destroy(g_gpiod);
            g_gpiod = NULL;
            return;
        }
        if (!plc_io_gpiod_has_held(g_gpiod)) {
            plc_io_gpiod_destroy(g_gpiod);
            g_gpiod = NULL;
        }
    }
}

/* Bind the saved map and a libgpiod driver for one RUN.
 * Returns 1 when real GPIO is owned, 0 when there is no saved map, -1 when
 * the pins cannot be claimed (busy, wrong chip, ...). */
static int bind_hardware_io(void)
{
    PlcIoMap map;
    PlcIoDriver driver;

    if (g_service == NULL) {
        return 0;
    }
    unbind_hardware_io();
    /* A held line survived the previous unbind, so drop the old handle now:
     * request next to it would hit EBUSY on our own claim. */
    if (g_gpiod != NULL) {
        plc_io_gpiod_destroy(g_gpiod);
        g_gpiod = NULL;
    }
    if (load_io_map(&map) != 0) {
        return 0;
    }
    /* Route PWM assignments before claiming the rest as GPIO. */
    (void)plc_io_rmio_apply(&map);
    g_gpiod = plc_io_gpiod_create(&map);
    if (g_gpiod == NULL) {
        return -1;
    }
    driver = plc_io_gpiod_driver(g_gpiod);
    if (plc_service_set_io(g_service, &map, &driver) != PLC_OK) {
        plc_io_gpiod_destroy(g_gpiod);
        g_gpiod = NULL;
        return -1;
    }
    g_io_map = map;
    g_io_bound = 1;
    return 1;
}

/* Y4 is a plain GPIO output only when the map assigns it a GPIO function;
 * otherwise the PWM enable bridge below owns it. */
static int y4_is_gpio_mapped(void)
{
    const PlcIoAssignment *assign;
    const PlcIoFunctionDef *fn;

    if (!g_io_bound) {
        return 0;
    }
    assign = &g_io_map.slots[PLC_IO_SLOT_Y4];
    if (assign->kind == PLC_IO_KIND_NONE || assign->pin < 0) {
        return 0;
    }
    fn = plc_io_function_at(assign->func);
    return fn != NULL && fn->function_id == PLC_IO_FUNC_ID_GPIO;
}

static void stop_plc(void)
{
    if (g_service != NULL) {
        (void)plc_service_command(g_service, PLC_CMD_STOP);
    }
    unbind_hardware_io();
    g_running = 0;
    g_scan_count = 0;
    /* Hand the pin back to the PWM page before the user can reach it. */
    (void)pwm_output_set(0);
    g_y4_applied = -1;
    pwm_ui_set_locked(0);
    set_run_button(0);
    refresh_all_cells();
    update_monitor();
    set_status("STOP - outputs are off");
}

static void sim_timer_cb(lv_timer_t *timer)
{
    (void)timer;

    /* The LVGL thread only pushes the simulated inputs and reads the latest
     * monitor snapshot. All scanning happens in the dedicated PLC thread. */
    sync_inputs_to_service();
    refresh_from_snapshot();
    g_running = g_snapshot.running != 0u;

    if (g_snapshot.fault) {
        g_running = 0;
        if (g_y4_applied != 0) {
            (void)pwm_output_set(0);
            g_y4_applied = 0;
        }
        unbind_hardware_io();
        pwm_ui_set_locked(0);
        set_run_button(0);
        set_status("FAULT L%u: %s", (unsigned)g_snapshot.fault_diag.line,
                   g_snapshot.fault_diag.message);
        return;
    }

    /* Y4 drives the PWM enable, so the write happens only on a real edge:
     * hammering sysfs every 50 ms would also re-claim the pin each scan.
     * When the I/O map owns Y4 as a GPIO output, gpiod writes it instead. */
    if (g_running && !y4_is_gpio_mapped()) {
        int y4 = g_snapshot.y[4] != 0u ? 1 : 0;

        if (y4 != g_y4_applied) {
            if (pwm_output_set(y4) != 0) {
                set_status("Y4: PWM enable write failed (mux not on PWM0_CH1?)");
            }
            g_y4_applied = y4;
        }
    }
}

/* Keep the selected cell inside the visible part of the scrolling canvas;
 * a BRANCH near the bottom edge otherwise grows the rung out of view. */
static void reveal_selection(void)
{
    lv_obj_t *target = NULL;
    int rung;
    int index;

    if (g_selected_rung < 0) {
        return;
    }
    if (g_selected_is_coil) {
        target = g_coil_cells[g_selected_rung];
    } else {
        for (rung = 0; rung < RUNG_COUNT && target == NULL; ++rung) {
            for (index = 0; index < g_cell_count[rung]; ++index) {
                CellRef *ref = &g_cell_refs[rung][index];

                if (ref->rung == g_selected_rung &&
                    ref->block == g_selected_block &&
                    ref->branch == g_selected_branch &&
                    ref->slot == g_selected_slot) {
                    target = g_cell_objs[rung][index];
                    break;
                }
            }
        }
        if (target == NULL && g_cursor_cell != NULL &&
            !lv_obj_has_flag(g_cursor_cell, LV_OBJ_FLAG_HIDDEN)) {
            target = g_cursor_cell;
        }
    }
    if (target != NULL) {
        lv_obj_scroll_to_view(target, LV_ANIM_OFF);
    }
}

static void select_slot(int rung, uint8_t block, uint8_t branch, uint8_t slot,
                        int is_coil)
{
    g_selected_rung = rung;
    g_selected_block = block;
    g_selected_branch = branch;
    g_selected_slot = slot;
    g_selected_is_coil = is_coil;
    refresh_all_cells();
    update_inspector();
    reveal_selection();
}

static void update_level_bar(void)
{
    uint8_t block;
    unsigned used = 0;

    if (g_level_label == NULL) {
        return;
    }
    if (g_selected_rung >= 0) {
        for (block = 0; block < PLC_MODEL_BLOCKS; ++block) {
            if (g_rungs[g_selected_rung].blocks[block].used) {
                ++used;
            }
        }
    }
    lv_label_set_text_fmt(g_level_label, "view: full tree | blocks %u/%u",
                          used, (unsigned)PLC_MODEL_BLOCKS);
}

static void cursor_event_cb(lv_event_t *event)
{
    (void)event;
    if (g_cursor_ref.rung < RUNG_COUNT) {
        select_slot(g_cursor_ref.rung, g_cursor_ref.block,
                    g_cursor_ref.branch, g_cursor_ref.slot, 0);
    }
}

/* Where the block that contains `block` lives. The root block is not in any
 * parent chain; its caller handles that case first. */
static int find_block_parent(const Rung *rung, uint8_t block,
                             uint8_t *parent_block, uint8_t *parent_branch,
                             uint8_t *parent_slot)
{
    int column;
    uint8_t outer;

    for (column = 0; column < CONTACT_COLS; ++column) {
        if (rung->chain[column].kind == PLC_SLOT_BLOCK &&
            rung->chain[column].block == block) {
            *parent_block = PLC_NO_BLOCK;
            *parent_branch = 0;
            *parent_slot = (uint8_t)column;
            return 1;
        }
    }
    for (outer = 0; outer < PLC_MODEL_BLOCKS; ++outer) {
        int branch;

        if (!rung->blocks[outer].used) {
            continue;
        }
        for (branch = 0; branch < BRANCH_COUNT; ++branch) {
            for (column = 0; column < CONTACT_COLS; ++column) {
                const PlcSlot *slot =
                    &rung->blocks[outer].branches[branch][column];

                if (slot->kind == PLC_SLOT_BLOCK && slot->block == block) {
                    *parent_block = outer;
                    *parent_branch = (uint8_t)branch;
                    *parent_slot = (uint8_t)column;
                    return 1;
                }
            }
        }
    }
    return 0;
}

/* Direction pad. NEXT creates the current empty slot (so the drawn wire is
 * real) and moves one slot right. BRANCH wraps only that slot in a parallel
 * block and puts the cursor on the new branch's first cell. JOIN returns to
 * the parent chain just after the enclosing block, i.e. the merge point. */
static void dir_step(int dir)
{
    Rung *rung;
    PlcSlot *slot;
    int target;
    int created = 0;

    if (g_selected_rung < 0) {
        set_status("Select a cell first");
        return;
    }
    if (g_selected_is_coil) {
        set_status("Output is selected; tap a contact cell first");
        return;
    }
    rung = &g_rungs[g_selected_rung];
    slot = selected_slot_ptr();
    if (slot == NULL) {
        set_status("That slot no longer exists");
        return;
    }

    if (dir == 1) { /* BRANCH */
        PlcSlot original;
        PlcSlot fresh;
        uint8_t group;

        if (slot->kind == PLC_SLOT_BLOCK) {
            set_status("A block cannot hold a branch; select a contact first");
            return;
        }
        if (g_running) {
            stop_plc();
        }
        original = *slot;
        if (original.kind == PLC_SLOT_EMPTY) {
            original.kind = PLC_SLOT_CONTACT;
            original.type = PLC_CONTACT_NO;
            original.device = default_contact_device(&original.address);
        }
        group = plc_rung_add_block(rung, slot);
        if (group == PLC_NO_BLOCK) {
            *slot = original;
            set_status("No room for another parallel block");
            return;
        }
        rung->blocks[group].branches[0][0] = original;
        memset(&fresh, 0, sizeof(fresh));
        fresh.kind = PLC_SLOT_CONTACT;
        fresh.type = PLC_CONTACT_NO;
        fresh.device = PLC_DEV_X;
        fresh.address = 0;
        rung->blocks[group].branches[1][0] = fresh;

        rebuild_canvas();
        select_slot(g_selected_rung, group, 1, 0, 0);
        set_status("Branch added at slot %d; cursor is on the new branch",
                   g_selected_slot + 1);
        return;
    }

    if (dir == 3) { /* JOIN */
        uint8_t parent_block;
        uint8_t parent_branch;
        uint8_t parent_slot;
        int root = rung_root_index(rung);

        if (g_selected_block == PLC_NO_BLOCK ||
            (root >= 0 && g_selected_block == (uint8_t)root)) {
            select_slot(g_selected_rung, PLC_NO_BLOCK, 0, 0, 1);
            set_status("Joined the output");
            return;
        }
        if (!find_block_parent(rung, g_selected_block, &parent_block,
                               &parent_branch, &parent_slot)) {
            set_status("Cannot find where this block is connected");
            return;
        }
        target = (int)parent_slot + 1;
        if (target >= CONTACT_COLS) {
            select_slot(g_selected_rung, PLC_NO_BLOCK, 0, 0, 1);
            set_status("Block is last; joined the output");
            return;
        }
        select_slot(g_selected_rung, parent_block, parent_branch,
                    (uint8_t)target, 0);
        set_status("Joined the parent chain after the block (slot %d)",
                   target + 1);
        return;
    }

    if (dir == 0 && slot->kind == PLC_SLOT_EMPTY) {
        if (g_running) {
            stop_plc();
        }
        slot->kind = PLC_SLOT_CONTACT;
        slot->type = PLC_CONTACT_NO;
        slot->device = default_contact_device(&slot->address);
        created = 1;
    }

    target = (int)g_selected_slot + (dir == 0 ? 1 : -1);
    if (target < 0 || target >= CONTACT_COLS) {
        if (created) {
            rebuild_canvas();
        }
        set_status(dir == 0 ? "End of this branch" : "Start of this branch");
        refresh_all_cells();
        return;
    }
    if (created) {
        rebuild_canvas();
    }
    select_slot(g_selected_rung, g_selected_block, g_selected_branch,
                (uint8_t)target, 0);

    {
        PlcSlot *next = selected_slot_ptr();

        if (next == NULL || next->kind == PLC_SLOT_EMPTY) {
            set_status("Next slot %d is empty; pick a component or a direction",
                       target + 1);
        } else {
            set_status("Joined the existing element at slot %d", target + 1);
        }
    }
}

static void dir_cb(lv_event_t *event)
{
    dir_step((int)(intptr_t)lv_event_get_user_data(event));
}

static void contact_cell_event_cb(lv_event_t *event)
{
    CellRef *ref = (CellRef *)lv_event_get_user_data(event);

    if (ref == NULL || ref->rung >= RUNG_COUNT) {
        return;
    }
    select_slot(ref->rung, ref->block, ref->branch, ref->slot, 0);
    if (ref->block == PLC_NO_BLOCK) {
        set_status("Selected rung %d / chain slot %d", ref->rung + 1,
                   ref->slot + 1);
    } else {
        set_status("Selected rung %d / block %u%c / slot %d", ref->rung + 1,
                   (unsigned)ref->block + 1u,
                   ref->branch == 0 ? 'A' : 'B', ref->slot + 1);
    }
}

static void coil_cell_event_cb(lv_event_t *event)
{
    CellRef *ref = (CellRef *)lv_event_get_user_data(event);

    if (ref == NULL) {
        return;
    }
    select_slot(ref->rung, PLC_NO_BLOCK, 0, 0, 1);
    set_status("Selected rung %d / output", ref->rung + 1);
}

static PlcDevice default_contact_device(uint16_t *address)
{
    *address = 0;
    return PLC_DEV_X;
}

static int coil_address_used(PlcDevice device, uint16_t address, int except)
{
    int rung;

    for (rung = 0; rung < RUNG_COUNT; ++rung) {
        if (rung == except || g_rungs[rung].coil == PLC_COIL_NONE) {
            continue;
        }
        if (g_rungs[rung].coil_device == device &&
            g_rungs[rung].coil_address == address) {
            return 1;
        }
    }
    return 0;
}

static int timer_address_used(uint16_t address, int except)
{
    int rung;

    for (rung = 0; rung < RUNG_COUNT; ++rung) {
        if (rung == except || g_rungs[rung].coil != PLC_COIL_TON) {
            continue;
        }
        if (g_rungs[rung].coil_address == address) {
            return 1;
        }
    }
    return 0;
}

static PlcDevice default_coil_device(uint16_t *address, int except)
{
    uint16_t i;

    for (i = 0; i < 5; ++i) {
        if (!coil_address_used(PLC_DEV_Y, i, except)) {
            *address = i;
            return PLC_DEV_Y;
        }
    }
    for (i = 0; i < 32; ++i) {
        if (!coil_address_used(PLC_DEV_M, i, except)) {
            *address = i;
            return PLC_DEV_M;
        }
    }
    *address = 0;
    return PLC_DEV_Y;
}

static uint16_t first_free_timer_address(int except)
{
    uint16_t i;

    for (i = 0; i < PLC_T_COUNT; ++i) {
        if (!timer_address_used(i, except)) {
            return i;
        }
    }
    return 0;
}

/* Clear the ladder and drop every editor view back to the rung chain. */
static void reset_rungs(void)
{
    int rung;

    memset(g_rungs, 0, sizeof(g_rungs));
    for (rung = 0; rung < RUNG_COUNT; ++rung) {
        plc_rung_clear(&g_rungs[rung]);
        (void)plc_rung_root_block(&g_rungs[rung]);
    }
    g_selected_rung = -1;
    g_selected_block = PLC_NO_BLOCK;
    g_selected_branch = 0;
    g_selected_slot = 0;
    g_selected_is_coil = 0;
}

static void clear_all(void)
{
    if (g_running) {
        stop_plc();
    }
    reset_rungs();
    rebuild_canvas();
    update_inspector();
    set_status("CLEAR - ladder is empty");
}

/* Drop one slot and close the gap, so the circuit reflows instead of leaving
 * a hole in the middle of a branch. */
static int chain_remove_slot(int rung, uint8_t block, uint8_t branch,
                             uint8_t slot)
{
    PlcSlot *slots = chain_at(rung, block, branch);
    int i;

    if (slots == NULL || slot >= CONTACT_COLS) {
        return 0;
    }
    plc_slot_clear(&g_rungs[rung], &slots[slot]);
    for (i = slot; i < CONTACT_COLS - 1; ++i) {
        slots[i] = slots[i + 1];
    }
    memset(&slots[CONTACT_COLS - 1], 0, sizeof(slots[CONTACT_COLS - 1]));
    return 1;
}

/* Open one slot at `slot` and shift the rest right. Refuses when the branch
 * is already full so nothing is silently dropped. */
static int chain_insert_slot(int rung, uint8_t block, uint8_t branch,
                             uint8_t slot)
{
    PlcSlot *slots = chain_at(rung, block, branch);
    int i;

    if (slots == NULL || slot >= CONTACT_COLS) {
        return 0;
    }
    if (slots[CONTACT_COLS - 1].kind != PLC_SLOT_EMPTY) {
        set_status("Branch is full; delete something first");
        return 0;
    }
    for (i = CONTACT_COLS - 1; i > slot; --i) {
        slots[i] = slots[i - 1];
    }
    memset(&slots[slot], 0, sizeof(slots[slot]));
    return 1;
}

static void toolbar_insert_cb(lv_event_t *event)
{
    (void)event;
    if (g_selected_rung < 0 || g_selected_is_coil) {
        set_status("Select a contact cell first");
        return;
    }
    if (g_running) {
        stop_plc();
    }
    if (!chain_insert_slot(g_selected_rung, g_selected_block,
                           g_selected_branch, g_selected_slot)) {
        return;
    }
    rebuild_canvas();
    update_inspector();
    set_status("Inserted a slot at %d", g_selected_slot + 1);
}

static void apply_tool(EditTool tool)
{
    Rung *rung;
    PlcSlot *slot;

    if (tool == TOOL_CLEAR) {
        clear_all();
        return;
    }

    if (g_selected_rung < 0) {
        set_status("Select a ladder cell first");
        return;
    }

    if (g_running) {
        stop_plc();
    }

    rung = &g_rungs[g_selected_rung];

    if (tool == TOOL_DELETE) {
        if (g_selected_is_coil) {
            rung->coil = PLC_COIL_NONE;
            refresh_all_cells();
            update_inspector();
            set_status("Deleted output");
            return;
        }
        slot = selected_slot_ptr();
        if (slot == NULL || slot->kind == PLC_SLOT_EMPTY) {
            set_status("Nothing to delete in that slot");
            return;
        }
        (void)chain_remove_slot(g_selected_rung, g_selected_block,
                                g_selected_branch, g_selected_slot);
        rebuild_canvas();
        update_inspector();
        set_status("Deleted slot and closed the gap");
        return;
    }

    if (tool == TOOL_NO || tool == TOOL_NC) {
        if (g_selected_is_coil) {
            set_status("Select a contact cell for NO/NC");
            return;
        }
        slot = selected_slot_ptr();
        if (slot == NULL) {
            return;
        }
        if (slot->kind == PLC_SLOT_BLOCK) {
            set_status("A block is expanded; select one of its contacts");
            return;
        }
        {
            int created = slot->kind == PLC_SLOT_EMPTY;

            if (created) {
                slot->device = default_contact_device(&slot->address);
            }
            slot->kind = PLC_SLOT_CONTACT;
            slot->type = tool == TOOL_NO ? PLC_CONTACT_NO : PLC_CONTACT_NC;
            if (created) {
                rebuild_canvas();
            } else {
                refresh_all_cells();
            }
        }
        update_inspector();
        set_status(tool == TOOL_NO ? "Placed NO contact" : "Placed NC contact");
        return;
    }

    if (!g_selected_is_coil) {
        g_selected_is_coil = 1;
        g_selected_slot = 0;
    }
    if (tool == TOOL_TON) {
        if (rung->coil != PLC_COIL_TON) {
            rung->coil_device = PLC_DEV_T;
            rung->coil_address = first_free_timer_address(g_selected_rung);
            if (rung->coil_time_ms == 0u) {
                rung->coil_time_ms = 1000u;
            }
        }
        rung->coil = PLC_COIL_TON;
        refresh_all_cells();
        update_inspector();
        set_status("Placed TON timer");
        return;
    }
    if (rung->coil != PLC_COIL_OUT && rung->coil != PLC_COIL_SET &&
        rung->coil != PLC_COIL_RST) {
        rung->coil_device = default_coil_device(&rung->coil_address,
                                                g_selected_rung);
    }
    rung->coil = tool == TOOL_OUT ? PLC_COIL_OUT :
                 tool == TOOL_SET ? PLC_COIL_SET : PLC_COIL_RST;
    refresh_all_cells();
    update_inspector();
    set_status(tool == TOOL_OUT ? "Placed OUT coil" :
               tool == TOOL_SET ? "Placed SET coil" : "Placed RST coil");
}

static void tool_event_cb(lv_event_t *event)
{
    EditTool tool = (EditTool)(intptr_t)lv_event_get_user_data(event);

    apply_tool(tool);
}

static void address_changed_cb(lv_event_t *event)
{
    PlcSlot *slot;
    Rung *rung;
    const AddrOption *options;
    int count;
    uint32_t selected;

    (void)event;
    if (g_updating_dropdown || g_selected_rung < 0) {
        return;
    }

    if (g_running) {
        stop_plc();
    }

    selected = lv_dropdown_get_selected(g_addr_dropdown);
    if (g_dropdown_is_coil) {
        options = g_dropdown_is_timer ? g_timer_options : g_coil_options;
        count = g_dropdown_is_timer ? g_timer_option_count :
                                        g_coil_option_count;
    } else {
        options = g_contact_options;
        count = g_contact_option_count;
    }
    if (selected >= (uint32_t)count) {
        return;
    }

    if (g_dropdown_is_coil) {
        rung = &g_rungs[g_selected_rung];
        if (rung->coil == PLC_COIL_NONE) {
            rung->coil = PLC_COIL_OUT;
        }
        rung->coil_device = options[selected].device;
        rung->coil_address = options[selected].address;
        refresh_all_cells();
    } else {
        slot = selected_slot_ptr();
        if (slot == NULL || slot->kind == PLC_SLOT_BLOCK) {
            return;
        }
        if (slot->kind == PLC_SLOT_EMPTY) {
            slot->kind = PLC_SLOT_CONTACT;
            slot->type = PLC_CONTACT_NO;
            rebuild_canvas();
        }
        slot->device = options[selected].device;
        slot->address = options[selected].address;
        refresh_all_cells();
    }
    update_inspector_labels();
    {
        char address[16];

        format_address(options[selected].device, options[selected].address,
                       address, sizeof(address));
        set_status("Device set to %s", address);
    }
}

static void start_plc(void)
{
    char source[4096];
    PlcProgram program;
    PlcProject project;
    PlcDiagnostic diag;
    int io_bound;

    memset(&project, 0, sizeof(project));
    project_build_from_rungs(&project);

    memset(&diag, 0, sizeof(diag));
    if (plc_project_compile(&project, source, sizeof(source), &diag) !=
        PLC_OK) {
        set_status("COMPILE: %s", diag.message);
        return;
    }
    memset(&diag, 0, sizeof(diag));
    if (plc_program_parse(&program, source, &diag) != PLC_OK) {
        set_status("COMPILE L%u: %s", (unsigned)diag.line, diag.message);
        return;
    }
    if (g_service == NULL) {
        set_status("PLC service is not available");
        return;
    }

    /* Bind real GPIO before START so the first scan already drives it. */
    io_bound = bind_hardware_io();

    (void)plc_service_set_program(g_service, &program);
    if (plc_service_command(g_service, PLC_CMD_START) != PLC_OK) {
        unbind_hardware_io();
        set_status("RUN command failed");
        return;
    }

    sync_inputs_to_service();
    g_running = 1;
    /* Y4 owns the PWM enable while running, unless the I/O map already gives
     * it a plain GPIO pin. Lock the PWM page so the two never race. */
    if (io_bound == 1 && y4_is_gpio_mapped()) {
        pwm_ui_set_locked(0);
    } else {
        pwm_ui_set_locked(1);
        g_y4_applied = -1;
    }
    set_run_button(1);
    if (io_bound == 1) {
        set_status("RUN - %u instructions, real I/O", (unsigned)program.count);
    } else if (io_bound == 0) {
        set_status("RUN - %u instructions, SIM (no io_map)",
                   (unsigned)program.count);
    } else {
        set_status("RUN - %u instructions, SIM (GPIO claim failed)",
                   (unsigned)program.count);
    }
    /* The snapshot may not have caught the START yet; paint with the RUN state
     * and let the periodic refresh confirm it. */
    refresh_from_snapshot();
}

static void run_button_event_cb(lv_event_t *event)
{
    (void)event;
    if (g_running) {
        stop_plc();
    } else {
        start_plc();
    }
}

static void back_event_cb(lv_event_t *event)
{
    (void)event;
    close_time_editor(0);
    if (g_project_keyboard != NULL &&
        !lv_obj_has_flag(g_project_keyboard, LV_OBJ_FLAG_HIDDEN)) {
        project_name_set(g_project_name_edit_backup);
        lv_keyboard_set_textarea(g_project_keyboard, NULL);
    }
    hide_project_keyboard();
    /* Leaving the editor does not stop the ladder: the scan thread is owned by
     * RUN/STOP alone. The screen is created once at startup, so g_service,
     * g_sim_timer and the outputs all keep running across the switch. */
    if (g_back_cb != NULL) {
        g_back_cb();
    }
}

static void create_header(lv_obj_t *parent)
{
    lv_obj_t *header = make_panel(parent, 0, 0, 1024, 58, 0x1B1E23, 0);
    lv_obj_t *accent;
    lv_obj_t *title;
    lv_obj_t *subtitle;
    lv_obj_t *mode;

    accent = make_panel(header, 0, 0, 1024, 3, C_ACCENT, 0);
    (void)accent;

    make_button(header, 12, 11, 84, 36, "< BACK", 0x2A2F37,
                back_event_cb, NULL);
    title = make_label(header, 112, 9, 380, 26, "PLC LADDER",
                       &lv_font_montserrat_24, C_TEXT);
    (void)title;
    subtitle = make_label(header, 112, 34, 460, 18,
                          "AutoShop-style relay editor  /  MAIN",
                          &lv_font_montserrat_12, C_MUTED);
    (void)subtitle;

    mode = make_panel(header, 760, 14, 68, 28, 0x213447, 4);
    (void)mode;
    {
        lv_obj_t *mode_label = make_label(header, 760, 18, 68, 20, "SIM",
                                          &lv_font_montserrat_14,
                                          C_ACCENT);
        lv_obj_set_style_text_align(mode_label, LV_TEXT_ALIGN_CENTER, 0);
    }

    g_run_button = make_button(header, 904, 11, 104, 36, "RUN", 0x238A4B,
                               run_button_event_cb, NULL);
    g_run_label = lv_obj_get_child(g_run_button, 0);
}

static void create_palette(lv_obj_t *parent)
{
    lv_obj_t *panel = make_panel(parent, 8, 64, 124, 500, C_PANEL, 6);
    lv_obj_t *title = make_label(panel, 10, 10, 104, 20, "COMPONENTS",
                                 &lv_font_montserrat_12, C_TEXT);
    (void)title;
    make_button(panel, 10, 38, 104, 44, "| |  NO", 0x2E353E,
                tool_event_cb, (void *)(intptr_t)TOOL_NO);
    make_button(panel, 10, 90, 104, 44, "|/|  NC", 0x2E353E,
                tool_event_cb, (void *)(intptr_t)TOOL_NC);
    make_button(panel, 10, 142, 104, 44, "( )  OUT", 0x253B55,
                tool_event_cb, (void *)(intptr_t)TOOL_OUT);
    make_button(panel, 10, 194, 104, 44, "(S)  SET", 0x253B55,
                tool_event_cb, (void *)(intptr_t)TOOL_SET);
    make_button(panel, 10, 246, 104, 44, "(R)  RST", 0x253B55,
                tool_event_cb, (void *)(intptr_t)TOOL_RST);
    make_button(panel, 10, 298, 104, 44, "(T)  TON", 0x253B55,
                tool_event_cb, (void *)(intptr_t)TOOL_TON);
    make_button(panel, 10, 350, 104, 44, "DELETE", 0x4A2D30,
                tool_event_cb, (void *)(intptr_t)TOOL_DELETE);
    make_button(panel, 10, 402, 104, 44, "CLEAR ALL", 0x3A2A2A,
                tool_event_cb, (void *)(intptr_t)TOOL_CLEAR);
    make_label(panel, 10, 454, 104, 40,
               "1. tap cell\n2. choose tool\n3. set device",
               &lv_font_montserrat_12, C_MUTED);
}

/* ---------- project save / load ---------- */

/* Copy one newline-delimited project name. Returning a pointer into `list`
 * would include every following name as well, corrupting SAVE/LOAD targets. */
static int project_name_at(const char *list, int index, char *out,
                           size_t out_size)
{
    const char *cursor = list;
    int i = 0;

    if (list == NULL || out == NULL || out_size == 0u || index < 0) {
        return 0;
    }
    while (*cursor != '\0') {
        const char *end = strchr(cursor, '\n');
        size_t length = end != NULL ? (size_t)(end - cursor) : strlen(cursor);

        if (i == index) {
            if (length >= out_size) {
                return 0;
            }
            memcpy(out, cursor, length);
            out[length] = '\0';
            return 1;
        }
        if (end == NULL) {
            break;
        }
        cursor = end + 1;
        ++i;
    }
    return 0;
}

/* Copy the editor's rungs into a project. The caller sets project.name to the
 * exact filename being written, so the in-file name never drifts from it. */
static void project_build_from_rungs(PlcProject *project)
{
    plc_project_init(project);
    project->scan_ms = 20u;
    memcpy(project->rungs, g_rungs, sizeof(project->rungs));
}

static void refresh_project_dropdown(void)
{
    PlcDiagnostic diag;
    int match = -1;
    int index = 0;

    memset(&diag, 0, sizeof(diag));
    g_project_list[0] = '\0';
    (void)plc_store_list_projects(&g_store_paths, g_project_list,
                                   sizeof(g_project_list), &diag);

    /* An empty directory is an empty list, not an existing project named
     * "demo". The name box is used to create the first project explicitly. */
    {
        size_t length = strlen(g_project_list);

        if (length > 0u && g_project_list[length - 1u] == '\n') {
            g_project_list[length - 1u] = '\0';
        }
    }

    /* Keep the dropdown on the active project instead of jumping to the first
     * entry, so the name shown after SAVE is the one that was written. */
    if (g_project_name[0] != '\0') {
        const char *cursor = g_project_list;

        while (cursor != NULL && *cursor != '\0') {
            const char *end = strchr(cursor, '\n');
            size_t length = end != NULL ? (size_t)(end - cursor) :
                                          strlen(cursor);

            if (length == strlen(g_project_name) &&
                strncmp(cursor, g_project_name, length) == 0) {
                match = index;
                break;
            }
            cursor = end != NULL ? end + 1 : NULL;
            ++index;
        }
    }

    if (g_project_dropdown != NULL) {
        lv_dropdown_set_options(g_project_dropdown,
                                g_project_list[0] != '\0' ? g_project_list :
                                                           "(no projects)");
        if (match >= 0) {
            lv_dropdown_set_selected(g_project_dropdown, (uint32_t)match);
        }
    }

    if (g_project_name[0] == '\0') {
        char selected[PLC_PROJECT_NAME_MAX];

        if (project_name_at(g_project_list, 0, selected, sizeof(selected))) {
            project_name_set(selected);
        } else if (g_project_name_ta != NULL &&
                   lv_textarea_get_text(g_project_name_ta)[0] == '\0') {
            /* First project on a fresh device: offer an editable default so
             * SAVE works without typing, while still letting the user name it. */
            project_name_set("project1");
        }
    }
}

/* Update the project name and mirror it into the name box. */
static void project_name_set(const char *name)
{
    (void)snprintf(g_project_name, sizeof(g_project_name), "%s", name);
    if (g_project_name_ta != NULL) {
        lv_textarea_set_text(g_project_name_ta, g_project_name);
    }
}

/* Read exactly what is in the name box. An empty box must not silently turn
 * SAVE/LOAD into an operation on a previously selected project. */
static void project_name_refresh_from_ta(void)
{
    const char *text;

    if (g_project_name_ta == NULL) {
        return;
    }
    text = lv_textarea_get_text(g_project_name_ta);
    (void)snprintf(g_project_name, sizeof(g_project_name), "%s",
                   text != NULL ? text : "");
}

static void hide_project_keyboard(void)
{
    if (g_project_keyboard != NULL) {
        lv_obj_add_flag(g_project_keyboard, LV_OBJ_FLAG_HIDDEN);
    }
}

static void project_keyboard_event_cb(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);

    if (g_keyboard_for_time) {
        g_keyboard_for_time = 0;
        lv_keyboard_set_textarea(g_project_keyboard, NULL);
        hide_project_keyboard();
        time_input_finish(code == LV_EVENT_READY);
        lv_keyboard_set_mode(g_project_keyboard, LV_KEYBOARD_MODE_TEXT_LOWER);
        return;
    }

    if (code == LV_EVENT_READY) {
        project_name_refresh_from_ta();
        if (g_project_name[0] == '\0') {
            set_status("Project name is empty");
        } else {
            set_status("Project name: %s", g_project_name);
        }
    } else {
        /* CANCEL restores both the text and the confirmed name. */
        project_name_set(g_project_name_edit_backup);
    }
    lv_keyboard_set_textarea(g_project_keyboard, NULL);
    hide_project_keyboard();
}

static void project_name_ta_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) {
        return;
    }
    if (g_project_keyboard == NULL || g_project_name_ta == NULL) {
        return;
    }
    close_time_editor(1);
    lv_keyboard_set_mode(g_project_keyboard, LV_KEYBOARD_MODE_TEXT_LOWER);
    project_name_refresh_from_ta();
    (void)snprintf(g_project_name_edit_backup,
                   sizeof(g_project_name_edit_backup), "%s", g_project_name);
    /* Append at the end rather than at whatever position the last edit left,
     * so typing always extends the visible name. */
    lv_textarea_set_cursor_pos(g_project_name_ta, LV_TEXTAREA_CURSOR_LAST);
    lv_keyboard_set_textarea(g_project_keyboard, g_project_name_ta);
    lv_obj_clear_flag(g_project_keyboard, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(g_project_keyboard);
    set_status("Enter 1-31 letters, digits, '_' or '-'; tap check to apply");
}

/* Tap the TIME box to type a delay on the shared keyboard (numeric mode). */
static void time_ta_event_cb(lv_event_t *event)
{
    Rung *rung = selected_timer_rung();

    if (lv_event_get_code(event) != LV_EVENT_CLICKED) {
        return;
    }
    if (g_project_keyboard == NULL || g_time_ta == NULL || rung == NULL) {
        return;
    }
    g_keyboard_for_time = 1;
    g_time_edit_rung = g_selected_rung;
    g_time_edit_backup = rung->coil_time_ms;
    lv_keyboard_set_mode(g_project_keyboard, LV_KEYBOARD_MODE_NUMBER);
    lv_textarea_set_cursor_pos(g_time_ta, LV_TEXTAREA_CURSOR_LAST);
    lv_keyboard_set_textarea(g_project_keyboard, g_time_ta);
    lv_obj_clear_flag(g_project_keyboard, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(g_project_keyboard);
    set_status("Enter TON delay in ms (1-%lu); tap check to apply",
               (unsigned long)TON_TIME_MAX_MS);
}

/* Leave the TIME editor when another control takes over. Valid digits are
 * already mirrored into the model, so the pending text is applied rather than
 * thrown away; only the BACK key and the keyboard's cancel key revert. */
static void close_time_editor(int apply)
{
    if (!g_keyboard_for_time) {
        return;
    }
    g_keyboard_for_time = 0;
    time_input_finish(apply);
    lv_keyboard_set_textarea(g_project_keyboard, NULL);
    hide_project_keyboard();
    lv_keyboard_set_mode(g_project_keyboard, LV_KEYBOARD_MODE_TEXT_LOWER);
}

/* NEW clears the name box so typing starts a fresh project instead of
 * appending to the currently selected one. */
static void project_new_cb(lv_event_t *event)
{
    (void)event;
    if (g_project_name_ta == NULL) {
        return;
    }
    (void)snprintf(g_project_name_edit_backup,
                   sizeof(g_project_name_edit_backup), "%s", g_project_name);
    g_project_name[0] = '\0';
    lv_textarea_set_text(g_project_name_ta, "");
    lv_textarea_set_cursor_pos(g_project_name_ta, LV_TEXTAREA_CURSOR_LAST);
    if (g_project_keyboard != NULL) {
        lv_keyboard_set_textarea(g_project_keyboard, g_project_name_ta);
        lv_obj_clear_flag(g_project_keyboard, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(g_project_keyboard);
    }
    set_status("New project: type a name, then SAVE");
}

/*
 * Rescan the project directory every time the list is about to open.
 *
 * The list used to be filled once at startup, so a project saved from another
 * session (or a /userdata mount that finished late) never showed up. Clicking
 * refreshes it, which is also before LVGL builds the popup, so the entries the
 * user sees are always the current ones.
 *
 * The name must be preserved: refresh_project_dropdown() re-selects the active
 * project by name, and clobbering it here would reset the Open selection to
 * the first entry mid-session.
 */
static void project_dropdown_open_cb(lv_event_t *event)
{
    (void)event;
    refresh_project_dropdown();
}

static void project_selected_cb(lv_event_t *event)
{
    uint32_t selected;
    char name[PLC_PROJECT_NAME_MAX];

    (void)event;
    if (g_project_dropdown == NULL) {
        return;
    }
    selected = lv_dropdown_get_selected(g_project_dropdown);
    if (project_name_at(g_project_list, (int)selected, name, sizeof(name))) {
        lv_keyboard_set_textarea(g_project_keyboard, NULL);
        hide_project_keyboard();
        project_name_set(name);
        set_status("Project selected: %s", g_project_name);
    }
}

static void project_save(void)
{
    PlcProject project;
    PlcDiagnostic diag;
    char target[PLC_PROJECT_NAME_MAX];

    close_time_editor(1);
    project_name_refresh_from_ta();
    lv_keyboard_set_textarea(g_project_keyboard, NULL);
    hide_project_keyboard();

    if (g_project_name[0] == '\0') {
        set_status("SAVE failed: enter a project name");
        return;
    }
    (void)snprintf(target, sizeof(target), "%s", g_project_name);
    memset(&diag, 0, sizeof(diag));
    if (plc_store_validate_name(target, &diag) != PLC_OK) {
        set_status("SAVE failed: %s", diag.message);
        return;
    }

    project_build_from_rungs(&project);
    (void)snprintf(project.name, sizeof(project.name), "%s", target);

    memset(&diag, 0, sizeof(diag));
    if (plc_store_save_project(&g_store_paths, target, &project, &diag) !=
        PLC_OK) {
        set_status("SAVE failed: %s", diag.message);
        return;
    }
    project_name_set(target);
    refresh_project_dropdown();
    set_status("SAVED %s", target);
}

static void project_load(void)
{
    PlcProject project;
    PlcDiagnostic diag;
    char target[PLC_PROJECT_NAME_MAX];

    close_time_editor(1);
    project_name_refresh_from_ta();
    lv_keyboard_set_textarea(g_project_keyboard, NULL);
    hide_project_keyboard();

    if (g_project_name[0] == '\0') {
        set_status("LOAD failed: enter a project name");
        return;
    }
    (void)snprintf(target, sizeof(target), "%s", g_project_name);
    memset(&diag, 0, sizeof(diag));
    if (plc_store_validate_name(target, &diag) != PLC_OK) {
        set_status("LOAD failed: %s", diag.message);
        return;
    }
    if (g_running) {
        stop_plc();
    }

    memset(&project, 0, sizeof(project));
    memset(&diag, 0, sizeof(diag));
    if (plc_store_load_project(&g_store_paths, target, &project, &diag) !=
        PLC_OK) {
        set_status("LOAD failed: %s", diag.message);
        return;
    }
    memcpy(g_rungs, project.rungs, sizeof(g_rungs));
    /* The selected filename is the project identity. A stale name inside an
     * imported JSON file must not redirect subsequent SAVE/DELETE operations. */
    g_selected_rung = -1;
    g_selected_is_coil = 0;
    project_name_set(target);
    rebuild_canvas();
    update_inspector();
    refresh_project_dropdown();
    set_status("LOADED %s", target);
}

static void project_delete(void)
{
    PlcDiagnostic diag;
    char target[PLC_PROJECT_NAME_MAX];

    close_time_editor(1);
    project_name_refresh_from_ta();
    lv_keyboard_set_textarea(g_project_keyboard, NULL);
    hide_project_keyboard();

    if (g_project_name[0] == '\0') {
        set_status("DELETE failed: enter a project name");
        return;
    }
    (void)snprintf(target, sizeof(target), "%s", g_project_name);
    memset(&diag, 0, sizeof(diag));
    if (plc_store_validate_name(target, &diag) != PLC_OK) {
        set_status("DELETE failed: %s", diag.message);
        return;
    }
    memset(&diag, 0, sizeof(diag));
    if (plc_store_delete_project(&g_store_paths, target, &diag) != PLC_OK) {
        set_status("DELETE failed: %s", diag.message);
        return;
    }
    /* The deleted name no longer exists: fall back to whatever remains. */
    g_project_name[0] = '\0';
    refresh_project_dropdown();
    set_status("DELETED %s", target);
}

static void project_save_cb(lv_event_t *event)
{
    (void)event;
    project_save();
}

static void project_load_cb(lv_event_t *event)
{
    (void)event;
    project_load();
}

static void project_delete_cb(lv_event_t *event)
{
    (void)event;
    project_delete();
}

static void create_ladder_canvas(lv_obj_t *parent)
{
    lv_obj_t *panel = make_panel(parent, 140, 64, 668, 500, C_PANEL, 6);
    lv_obj_t *canvas;
    lv_obj_t *content;

    (void)make_label(panel, 12, 9, 180, 22, "LADDER / MAIN",
                     &lv_font_montserrat_16, C_TEXT);
    /* The whole tree is on screen; there is no per-block level to open. */
    g_level_label = make_label(panel, 196, 13, 244, 18,
                               "view: full tree", &lv_font_montserrat_12,
                               C_MUTED);
    make_button(panel, 448, 6, 212, 32, "INS at cursor", 0x2E353E,
                toolbar_insert_cb, NULL);

    /* Direction pad on its own row: these are the main drawing controls, so
     * they get big targets. The ladder below keeps a scrollbar, which is why
     * it can afford to be a little shorter. */
    g_dir_btns[0] = make_button(panel, 8, 46, 150, 46, "NEXT  >", 0x253B55,
                                dir_cb, (void *)(intptr_t)0);
    g_dir_btns[1] = make_button(panel, 166, 46, 150, 46, "BRANCH v", 0x2E353E,
                                dir_cb, (void *)(intptr_t)1);
    g_dir_btns[2] = make_button(panel, 324, 46, 150, 46, "<  BACK", 0x2E353E,
                                dir_cb, (void *)(intptr_t)2);
    g_dir_btns[3] = make_button(panel, 482, 46, 170, 46, "JOIN ^", 0x4A2D30,
                                dir_cb, (void *)(intptr_t)3);

    /* Project bar: pick an existing project, type a name for a new one, then
     * save / load / delete. */
    {
        lv_obj_t *bar = make_panel(panel, 8, 100, 652, 40, C_CANVAS, 4);

        make_label(bar, 8, 11, 40, 18, "OPEN",
                   &lv_font_montserrat_12, C_MUTED);
        g_project_dropdown = lv_dropdown_create(bar);
        lv_obj_set_pos(g_project_dropdown, 50, 4);
        lv_obj_set_size(g_project_dropdown, 190, 32);
        lv_obj_set_style_bg_color(g_project_dropdown,
                                  lv_color_hex(C_CANVAS), 0);
        lv_obj_set_style_border_width(g_project_dropdown, 1, 0);
        lv_obj_set_style_border_color(g_project_dropdown,
                                      lv_color_hex(C_BORDER), 0);
        lv_obj_set_style_text_color(g_project_dropdown,
                                    lv_color_hex(C_TEXT), 0);
        lv_obj_set_style_text_font(g_project_dropdown,
                                   &lv_font_montserrat_14, 0);
        lv_obj_add_event_cb(g_project_dropdown, project_selected_cb,
                            LV_EVENT_VALUE_CHANGED, NULL);
        lv_obj_add_event_cb(g_project_dropdown, project_dropdown_open_cb,
                            LV_EVENT_CLICKED, NULL);

        /* Editable name: type a new project name, or pick one above to fill
         * this box. SAVE always uses the text in this box. */
        g_project_name_ta = lv_textarea_create(bar);
        lv_obj_set_pos(g_project_name_ta, 246, 4);
        lv_obj_set_size(g_project_name_ta, 156, 32);
        lv_textarea_set_one_line(g_project_name_ta, true);
        lv_textarea_set_max_length(g_project_name_ta,
                                   PLC_PROJECT_NAME_MAX - 1u);
        lv_textarea_set_placeholder_text(g_project_name_ta, "new name");
        lv_textarea_set_accepted_chars(g_project_name_ta, PROJECT_NAME_CHARS);
        lv_obj_set_style_bg_color(g_project_name_ta,
                                  lv_color_hex(C_CELL), 0);
        lv_obj_set_style_bg_opa(g_project_name_ta, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(g_project_name_ta, 1, 0);
        lv_obj_set_style_border_color(g_project_name_ta,
                                      lv_color_hex(C_BORDER), 0);
        lv_obj_set_style_text_color(g_project_name_ta,
                                    lv_color_hex(C_TEXT), 0);
        lv_obj_set_style_text_font(g_project_name_ta,
                                   &lv_font_montserrat_14, 0);
        lv_obj_set_style_pad_all(g_project_name_ta, 4, 0);
        lv_obj_add_event_cb(g_project_name_ta, project_name_ta_event_cb,
                            LV_EVENT_CLICKED, NULL);

        make_button(bar, 408, 4, 52, 32, "NEW", 0x2E353E,
                    project_new_cb, NULL);
        make_button(bar, 466, 4, 52, 32, "SAVE", 0x238A4B,
                    project_save_cb, NULL);
        make_button(bar, 524, 4, 52, 32, "LOAD", 0x253B55,
                    project_load_cb, NULL);
        make_button(bar, 582, 4, 62, 32, "DEL", 0x4A2D30,
                    project_delete_cb, NULL);
    }

    canvas = make_panel(panel, 8, 146, 652, CANVAS_H, C_CANVAS, 4);
    lv_obj_set_style_border_width(canvas, 1, 0);
    lv_obj_set_style_border_color(canvas, lv_color_hex(C_GRID), 0);
    lv_obj_add_flag(canvas, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(canvas, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(canvas, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_style_width(canvas, 4, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_color(canvas, lv_color_hex(C_BORDER),
                              LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(canvas, LV_OPA_COVER, LV_PART_SCROLLBAR);

    content = lv_obj_create(canvas);
    lv_obj_remove_style_all(content);
    lv_obj_set_pos(content, 0, 0);
    lv_obj_set_size(content, CANVAS_W, CANVAS_H);
    lv_obj_clear_flag(content, LV_OBJ_FLAG_SCROLLABLE);
    g_canvas_content = content;
    lv_obj_add_event_cb(content, canvas_blank_event_cb, LV_EVENT_CLICKED,
                        NULL);

    rebuild_canvas();
}

static void create_inspector(lv_obj_t *parent)
{
    lv_obj_t *panel = make_panel(parent, 816, 64, 200, 500, C_PANEL, 6);
    lv_obj_t *title;
    lv_obj_t *separator;
    int i;
    int y;

    title = make_label(panel, 12, 9, 160, 20, "INSPECTOR",
                       &lv_font_montserrat_14, C_TEXT);
    (void)title;
    g_sel_label = make_label(panel, 12, 32, 176, 18, "No cell selected",
                             &lv_font_montserrat_12, C_TEXT);
    g_kind_label = make_label(panel, 12, 52, 176, 18, "Select a ladder cell",
                              &lv_font_montserrat_12, C_MUTED);

    make_label(panel, 12, 76, 100, 16, "DEVICE",
               &lv_font_montserrat_12, C_MUTED);
    g_addr_dropdown = lv_dropdown_create(panel);
    lv_obj_set_pos(g_addr_dropdown, 12, 94);
    lv_obj_set_size(g_addr_dropdown, 176, 36);
    lv_obj_set_style_bg_color(g_addr_dropdown,
                              lv_color_hex(C_CANVAS), 0);
    lv_obj_set_style_border_width(g_addr_dropdown, 1, 0);
    lv_obj_set_style_border_color(g_addr_dropdown,
                                  lv_color_hex(C_BORDER), 0);
    lv_obj_set_style_text_color(g_addr_dropdown,
                                lv_color_hex(C_TEXT), 0);
    lv_obj_set_style_text_font(g_addr_dropdown,
                               &lv_font_montserrat_14, 0);
    lv_obj_add_event_cb(g_addr_dropdown, address_changed_cb,
                        LV_EVENT_VALUE_CHANGED, NULL);

    make_label(panel, 12, 138, 100, 16, "TIME (ms)",
               &lv_font_montserrat_12, C_MUTED);
    g_time_ta = lv_textarea_create(panel);
    lv_obj_set_pos(g_time_ta, 12, 156);
    lv_obj_set_size(g_time_ta, 176, 36);
    lv_textarea_set_one_line(g_time_ta, true);
    lv_textarea_set_max_length(g_time_ta, 10);
    lv_textarea_set_accepted_chars(g_time_ta, "0123456789");
    lv_textarea_set_placeholder_text(g_time_ta, "e.g. 1000");
    lv_obj_set_style_bg_color(g_time_ta, lv_color_hex(C_CANVAS), 0);
    lv_obj_set_style_bg_opa(g_time_ta, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(g_time_ta, 1, 0);
    lv_obj_set_style_border_color(g_time_ta, lv_color_hex(C_BORDER), 0);
    lv_obj_set_style_text_color(g_time_ta, lv_color_hex(C_TEXT), 0);
    lv_obj_set_style_text_font(g_time_ta, &lv_font_montserrat_14, 0);
    lv_obj_set_style_pad_all(g_time_ta, 4, 0);
    lv_obj_add_flag(g_time_ta, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(g_time_ta, time_ta_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(g_time_ta, time_input_changed_cb,
                        LV_EVENT_VALUE_CHANGED, NULL);

    separator = make_panel(panel, 12, 198, 176, 1, C_BORDER, 0);
    (void)separator;

    make_label(panel, 12, 208, 176, 18, "SIM INPUTS",
               &lv_font_montserrat_12, C_MUTED);
    for (i = 0; i < 4; ++i) {
        char name[8];
        lv_obj_t *label;

        y = 234 + i * 32;
        (void)snprintf(name, sizeof(name), "X%d", i);
        label = make_label(panel, 16, y + 2, 40, 20, name,
                           &lv_font_montserrat_14, C_TEXT);
        (void)label;
        g_input_switches[i] = lv_switch_create(panel);
        lv_obj_set_pos(g_input_switches[i], 126, y);
        lv_obj_set_size(g_input_switches[i], 44, 24);
        lv_obj_set_style_bg_color(g_input_switches[i],
                                  lv_color_hex(0x3B424C), 0);
        lv_obj_set_style_bg_color(g_input_switches[i],
                                  lv_color_hex(C_ACCENT),
                                  LV_STATE_CHECKED);
    }

    separator = make_panel(panel, 12, 362, 176, 1, C_BORDER, 0);
    (void)separator;
    make_label(panel, 12, 372, 176, 18, "MONITOR",
               &lv_font_montserrat_12, C_MUTED);
    g_monitor_label = make_label(panel, 12, 390, 176, 104, "",
                                 &lv_font_montserrat_12, C_TEXT);
}

static void create_status_bar(lv_obj_t *parent)
{
    lv_obj_t *bar = make_panel(parent, 0, 570, 1024, 30, 0x111317, 0);

    g_status_label = make_label(bar, 12, 6, 760, 20,
                                "STOP - select a cell", &lv_font_montserrat_12,
                                C_MUTED);
    g_scan_label = make_label(bar, 780, 6, 232, 20, "SCAN 0",
                              &lv_font_montserrat_12, C_MUTED);
    lv_obj_set_style_text_align(g_scan_label, LV_TEXT_ALIGN_RIGHT, 0);
}

/* Shared LVGL keyboard used by the project-name text area. It is hidden until
 * the name box is tapped, then floats on top of the ladder. */
static void create_project_keyboard(lv_obj_t *parent)
{
    g_project_keyboard = lv_keyboard_create(parent);
    lv_obj_set_size(g_project_keyboard, LV_PCT(100), PROJECT_KEYBOARD_HEIGHT);
    lv_obj_align(g_project_keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_add_flag(g_project_keyboard, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(g_project_keyboard, project_keyboard_event_cb,
                        LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(g_project_keyboard, project_keyboard_event_cb,
                        LV_EVENT_CANCEL, NULL);
    lv_keyboard_set_mode(g_project_keyboard, LV_KEYBOARD_MODE_TEXT_LOWER);
}

static void init_demo_ladder(void)
{
    /* Start empty: every rung keeps its A/B rows as clickable insertion
     * points, so the user draws from scratch instead of editing a sample.
     * Existing projects are loaded from the project bar. */
    reset_rungs();
}

void create_plc_screen(lv_obj_t *parent, plc_ui_back_cb_t back_cb)
{
    g_screen = parent;
    g_back_cb = back_cb;

    lv_obj_clear_flag(g_screen, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(g_screen, lv_color_hex(C_BG), 0);

    build_address_options();
    init_demo_ladder();

    /* Project storage: default /userdata/plc, overridable at build time. */
    plc_store_paths_init(&g_store_paths, getenv("PLC_PROJECT_DIR"));
    g_project_name[0] = '\0';

    /* Dedicated scan thread. The LVGL thread never runs plc_scan(). */
    g_service = plc_service_create(20u);
    if (g_service != NULL) {
        (void)plc_service_start_thread(g_service);
    }

    create_header(g_screen);
    create_palette(g_screen);
    create_ladder_canvas(g_screen);
    create_inspector(g_screen);
    create_status_bar(g_screen);
    create_project_keyboard(g_screen);

    refresh_project_dropdown();

    refresh_all_cells();
    update_inspector();
    update_monitor();
    set_run_button(0);
    set_status("STOP - empty ladder; tap a cell, then use the arrows");

    g_sim_timer = lv_timer_create(sim_timer_cb, 50, NULL);

    /* Bench hooks: load a named project and/or enter RUN without a touch
     * event. Useful when checking a saved ladder on the board. */
    {
        const char *load_name = getenv("PLC_UI_LOAD");

        if (load_name != NULL && load_name[0] != '\0') {
            project_name_set(load_name);
            project_load();
        }
    }
    if (getenv("PLC_UI_RUN") != NULL) {
        start_plc();
    }

    /* Optional smoke-test path: run the demo with X0/X1 on and capture the
     * result without needing a touch event. */
    if (getenv("PLC_UI_AUTORUN") != NULL) {
        lv_obj_add_state(g_input_switches[0], LV_STATE_CHECKED);
        start_plc();
    }

    /* Optional project round-trip smoke test: fill the name box, SAVE, clear
     * the ladder, LOAD, and report through the status bar. It drives the same
     * callbacks the buttons use, so the textarea -> filename path is covered
     * without a touch event. */
    plc_ui_selftest_schedule();
}

/* ---------- smoke tests ---------- */

/*
 * Bench self-tests.
 *
 * Each case is one scenario with its own driver. Adding a case means adding a
 * row here, not another environment variable and another `if (getenv(...))`:
 * `PLC_UI_SELFTEST=all` runs the table, and `PLC_UI_SELFTEST=<tag>` runs one
 * entry. The old per-case variables still work so existing scripts and notes
 * keep functioning.
 *
 * A case belongs on the bench only when it cannot be checked without LVGL:
 * everything else is cheaper and more reliable as a host test.
 */
typedef struct {
    const char *tag;          /* selector for PLC_UI_SELFTEST */
    const char *legacy_env;   /* the per-case variable this used to need */
    lv_timer_cb_t driver;
} PlcSmokeCase;

static const PlcSmokeCase k_smoke_cases[] = {
    {"project", "PLC_UI_PROJECT_SMOKE", project_smoke_cb},
    {"par", "PLC_UI_PAR_SMOKE", par_smoke_cb},
    {"dir", "PLC_UI_DIR_SMOKE", dir_smoke_cb},
    {"ins", "PLC_UI_INS_SMOKE", ins_smoke_cb},
    {"br", "PLC_UI_BR_SMOKE", br_smoke_cb},
    {"time", "PLC_UI_TIME_SMOKE", time_smoke_cb},
    {"render", "PLC_UI_RENDER_SMOKE", render_smoke_cb},
    {"blank", "PLC_UI_BLANK_SMOKE", blank_smoke_cb},
};

/* Start one case: `selector` is either a tag or "all". Returns the number of
 * cases started, so a typo shows up as zero instead of silence. */
static int plc_ui_selftest_start(const char *selector)
{
    size_t i;
    int started = 0;

    if (selector == NULL || selector[0] == '\0') {
        return 0;
    }
    for (i = 0; i < sizeof(k_smoke_cases) / sizeof(k_smoke_cases[0]); ++i) {
        const PlcSmokeCase *entry = &k_smoke_cases[i];

        if (strcmp(selector, "all") == 0 || strcmp(selector, entry->tag) == 0) {
            (void)lv_timer_create(entry->driver, 400, NULL);
            ++started;
        }
    }
    return started;
}

/* Wire the bench hooks. Called once after the screen is built. */
static void plc_ui_selftest_schedule(void)
{
    size_t i;
    const char *selector = getenv("PLC_UI_SELFTEST");

    if (selector != NULL) {
        if (plc_ui_selftest_start(selector) == 0) {
            set_status("SELFTEST: unknown case '%s'", selector);
        }
        return;
    }
    /* Legacy per-case variables keep working. */
    for (i = 0; i < sizeof(k_smoke_cases) / sizeof(k_smoke_cases[0]); ++i) {
        if (getenv(k_smoke_cases[i].legacy_env) != NULL) {
            (void)lv_timer_create(k_smoke_cases[i].driver, 400, NULL);
        }
    }
}

static int smoke_root(int rung)
{
    return rung_root_index(&g_rungs[rung]);
}

/* Place one NO contact through the real selection + tool path, then name it.
 * Keeping this on the same callbacks as the buttons makes the smoke tests
 * cover the editing model instead of poking the arrays directly. */
static void smoke_place(int rung, uint8_t block, uint8_t branch, uint8_t slot,
                        uint16_t address)
{
    PlcSlot *placed;

    select_slot(rung, block, branch, slot, 0);
    apply_tool(TOOL_NO);
    placed = slot_at(rung, block, branch, slot);
    if (placed != NULL) {
        placed->device = PLC_DEV_X;
        placed->address = address;
    }
}

static void smoke_coil(int rung)
{
    select_slot(rung, PLC_NO_BLOCK, 0, 0, 1);
    apply_tool(TOOL_OUT);
    refresh_all_cells();
}

static int smoke_truth_two_rows(int bits)
{
    int x0 = bits & 1;
    int x1 = (bits >> 1) & 1;
    int x2 = (bits >> 2) & 1;
    int x3 = (bits >> 3) & 1;

    return (x0 && x1) || (x2 && x3);
}

static int smoke_truth_insert(int bits)
{
    int x0 = bits & 1;
    int x1 = (bits >> 1) & 1;
    int x2 = (bits >> 2) & 1;

    return x0 && x2 && x1;
}

static int smoke_truth_branch(int bits)
{
    int x0 = bits & 1;
    int x1 = (bits >> 1) & 1;
    int x2 = (bits >> 2) & 1;

    return x0 && (x1 || x2);
}

/* Compile, parse and scan every input combination. Returns the number of
 * mismatches, or -1 when compilation itself failed. */
static int smoke_verify(PlcProject *project, int input_count,
                        int (*expected)(int), const char *tag)
{
    char source[4096];
    PlcProgram program;
    PlcMemory memory;
    PlcRuntime runtime;
    PlcDiagnostic diag;
    int bits;
    int bad = 0;

    memset(&diag, 0, sizeof(diag));
    if (plc_project_compile(project, source, sizeof(source), &diag) != PLC_OK) {
        set_status("%s FAIL: compile: %s", tag, diag.message);
        return -1;
    }
    memset(&diag, 0, sizeof(diag));
    if (plc_program_parse(&program, source, &diag) != PLC_OK) {
        set_status("%s FAIL: parse: %s", tag, diag.message);
        return -1;
    }
    plc_memory_init(&memory);
    plc_runtime_init(&runtime);
    for (bits = 0; bits < (1 << input_count); ++bits) {
        int i;

        for (i = 0; i < input_count; ++i) {
            plc_memory_set_bit(&memory, PLC_DEV_X, (uint16_t)i,
                               (uint8_t)((bits >> i) & 1));
        }
        memset(&diag, 0, sizeof(diag));
        if (plc_scan(&program, &memory, &runtime,
                     (uint64_t)(bits + 1) * 10u, &diag) != PLC_OK) {
            set_status("%s FAIL: scan: %s", tag, diag.message);
            return -1;
        }
        if ((plc_memory_get_bit(&memory, PLC_DEV_Y, 0) != 0u) !=
            (expected(bits) != 0)) {
            ++bad;
        }
    }
    return bad;
}

static void smoke_write_il(const char *path, const PlcProject *project,
                           int bad)
{
    char source[4096];
    PlcDiagnostic diag;
    FILE *log;

    memset(&diag, 0, sizeof(diag));
    if (plc_project_compile((PlcProject *)project, source, sizeof(source),
                            &diag) != PLC_OK) {
        return;
    }
    log = fopen(path, "w");
    if (log != NULL) {
        fprintf(log, "bad=%d\nil:\n%s", bad, source);
        fclose(log);
    }
}

/* One-shot project round-trip used by PLC_UI_PROJECT_SMOKE. */
static void project_smoke_cb(lv_timer_t *timer)
{
    const char *name = getenv("PLC_UI_PROJECT_SMOKE");
    char before[PLC_PROJECT_NAME_MAX];
    char after[PLC_PROJECT_NAME_MAX];
    int root;
    FILE *log;

    lv_timer_delete(timer);

    if (name == NULL || name[0] == '\0') {
        name = "smoke";
    }

    /* Build a small ladder through the real editing tools. */
    reset_rungs();
    root = smoke_root(0);
    smoke_place(0, (uint8_t)root, 0, 0, 0);
    smoke_coil(0);

    /* Simulate choosing NEW and typing the name. */
    project_new_cb(NULL);
    lv_textarea_set_text(g_project_name_ta, name);
    project_name_refresh_from_ta();

    project_save();
    (void)snprintf(before, sizeof(before), "%s", g_project_name);

    clear_all();
    project_load();
    (void)snprintf(after, sizeof(after), "%s", g_project_name);

    /* Walk every dropdown entry: each must yield exactly one project name,
     * never the newline-joined remainder of the list. */
    {
        int dropdown_bad = 0;
        int options = 1;
        const char *p;
        PlcSlot *reloaded;

        for (p = g_project_list; *p != '\0'; ++p) {
            if (*p == '\n') {
                ++options;
            }
        }
        for (int i = 0; i < options; ++i) {
            PlcDiagnostic name_diag;

            lv_dropdown_set_selected(g_project_dropdown, (uint32_t)i);
            project_selected_cb(NULL);
            memset(&name_diag, 0, sizeof(name_diag));
            if (g_project_name[0] == '\0' ||
                strchr(g_project_name, '\n') != NULL ||
                plc_store_validate_name(g_project_name, &name_diag) != PLC_OK) {
                ++dropdown_bad;
            }
        }
        project_name_set(after);

        root = smoke_root(0);
        reloaded = root >= 0 ? slot_at(0, (uint8_t)root, 0, 0) : NULL;
        log = fopen("/tmp/plc_smoke.log", "w");
        if (log != NULL) {
            fprintf(log,
                    "asked=%s saved=%s loaded=%s rung0_coil=%d type=%d "
                    "options=%d dropdown_bad=%d\n",
                    name, before, after, (int)g_rungs[0].coil,
                    reloaded != NULL ? (int)reloaded->type : -1, options,
                    dropdown_bad);
            fclose(log);
        }
        if (before[0] == '\0' || strcmp(before, after) != 0) {
            set_status("SMOKE FAIL: saved '%s' loaded '%s'", before, after);
        } else if (g_rungs[0].coil == PLC_COIL_NONE) {
            set_status("SMOKE FAIL: %s reloaded without rungs", after);
        } else if (dropdown_bad != 0) {
            set_status("SMOKE FAIL: %d dropdown name(s) malformed",
                       dropdown_bad);
        } else {
            set_status("SMOKE OK: %s saved+reloaded, %d names clean", after,
                       options);
        }
        return;
    }
}

/* (X0*X1) + (X2*X3) built through the tool buttons, then saved, loaded,
 * compiled and scanned for every input combination. */
static void par_smoke_cb(lv_timer_t *timer)
{
    PlcProject project;
    int root;
    int bad;

    lv_timer_delete(timer);
    reset_rungs();
    root = smoke_root(0);

    smoke_place(0, (uint8_t)root, 0, 0, 0);
    smoke_place(0, (uint8_t)root, 0, 1, 1);
    smoke_place(0, (uint8_t)root, 1, 0, 2);
    smoke_place(0, (uint8_t)root, 1, 1, 3);
    smoke_coil(0);

    project_new_cb(NULL);
    lv_textarea_set_text(g_project_name_ta, "par_smoke");
    project_name_refresh_from_ta();
    project_save();
    clear_all();
    project_load();

    memset(&project, 0, sizeof(project));
    project_build_from_rungs(&project);
    bad = smoke_verify(&project, 4, smoke_truth_two_rows, "PAR");
    if (bad >= 0) {
        smoke_write_il("/tmp/plc_par.log", &project, bad);
        set_status(bad == 0 ? "PAR OK: (X0*X1)+(X2*X3) verified" :
                              "PAR FAIL: truth table mismatch");
    }
}

/* Draw the same circuit only with NEXT / JOIN, exactly as a user would. */
static void dir_smoke_cb(lv_timer_t *timer)
{
    PlcProject project;
    int root;
    int bad;

    lv_timer_delete(timer);
    reset_rungs();
    root = smoke_root(0);

    select_slot(0, (uint8_t)root, 0, 0, 0);
    dir_step(0);
    dir_step(0);
    select_slot(0, (uint8_t)root, 1, 0, 0);
    dir_step(0);
    dir_step(0);
    select_slot(0, (uint8_t)root, 1, 1, 0);
    dir_step(3); /* JOIN on the root block selects the output */
    apply_tool(TOOL_OUT);

    smoke_place(0, (uint8_t)root, 0, 0, 0);
    smoke_place(0, (uint8_t)root, 0, 1, 1);
    smoke_place(0, (uint8_t)root, 1, 0, 2);
    smoke_place(0, (uint8_t)root, 1, 1, 3);

    memset(&project, 0, sizeof(project));
    project_build_from_rungs(&project);
    bad = smoke_verify(&project, 4, smoke_truth_two_rows, "DIR");
    if (bad >= 0) {
        smoke_write_il("/tmp/plc_dir.log", &project, bad);
        set_status(bad == 0 ? "DIR OK: clicks produced (X0*X1)+(X2*X3)" :
                              "DIR FAIL: truth table mismatch");
    }
}

/* Insert in the middle must shift the rest right: X0*X1 -> X0*X2*X1. */
static void ins_smoke_cb(lv_timer_t *timer)
{
    PlcProject project;
    int root;
    int bad;

    lv_timer_delete(timer);
    reset_rungs();
    root = smoke_root(0);

    smoke_place(0, (uint8_t)root, 0, 0, 0);
    smoke_place(0, (uint8_t)root, 0, 1, 1);
    select_slot(0, (uint8_t)root, 0, 1, 0);
    toolbar_insert_cb(NULL);
    smoke_place(0, (uint8_t)root, 0, 1, 2);
    smoke_coil(0);

    memset(&project, 0, sizeof(project));
    project_build_from_rungs(&project);
    bad = smoke_verify(&project, 3, smoke_truth_insert, "INS");
    if (bad >= 0) {
        smoke_write_il("/tmp/plc_ins.log", &project, bad);
        set_status(bad == 0 ? "INS OK: middle insert reflowed" :
                              "INS FAIL: truth table mismatch");
    }
}

/* BRANCH must wrap only the selected element: X0*X1 plus a branch on X1 is
 * X0*(X1+X2), not (X0*X1)+X2. */
static void br_smoke_cb(lv_timer_t *timer)
{
    PlcProject project;
    PlcLayout layout;
    int root;
    int group;
    int bad;

    lv_timer_delete(timer);
    reset_rungs();
    root = smoke_root(0);

    smoke_place(0, (uint8_t)root, 0, 0, 0);
    smoke_place(0, (uint8_t)root, 0, 1, 1);
    select_slot(0, (uint8_t)root, 0, 1, 0);
    dir_step(1);
    group = (int)g_selected_block;
    if (group >= 0 && group < (int)PLC_MODEL_BLOCKS) {
        PlcSlot *branch = slot_at(0, (uint8_t)group, 1, 0);

        if (branch != NULL) {
            branch->device = PLC_DEV_X;
            branch->address = 2;
        }
    }
    smoke_coil(0);
    (void)plc_layout_rung(&g_rungs[0], &layout);

    memset(&project, 0, sizeof(project));
    project_build_from_rungs(&project);
    bad = smoke_verify(&project, 3, smoke_truth_branch, "BR");
    if (bad >= 0) {
        smoke_write_il("/tmp/plc_br.log", &project, bad);
        set_status(bad == 0 && layout.rows >= 2u ?
                       "BR OK: branch stays on its column" :
                       bad == 0 ? "BR FAIL: layout did not grow" :
                                  "BR FAIL: truth table mismatch");
    }
}

/* Rendering-layer check: a four-row nested rung must stack the next rung
 * below it, and the bottom branch's contact must sit three row pitches down
 * from the top. This is the part the old fixed 84 px row could not do. */
static void render_smoke_cb(lv_timer_t *timer)
{
    PlcLayout layout;
    PlcProject project;
    int root;
    int group1;
    int group2;
    int rows_ok;
    int stack_ok;
    int cell_ok = 0;
    int i;
    FILE *log;

    lv_timer_delete(timer);
    reset_rungs();
    root = smoke_root(0);

    /* X0 * (X1 + (X2 + X3)): three blocks, four rows. */
    smoke_place(0, (uint8_t)root, 0, 0, 0);
    select_slot(0, (uint8_t)root, 0, 1, 0);
    dir_step(1);
    group1 = (int)g_selected_block;
    if (group1 >= 0 && group1 < (int)PLC_MODEL_BLOCKS) {
        PlcSlot *branch = slot_at(0, (uint8_t)group1, 1, 0);

        if (branch != NULL) {
            branch->device = PLC_DEV_X;
            branch->address = 1;
        }
        select_slot(0, (uint8_t)group1, 1, 0, 0);
        dir_step(1);
        group2 = (int)g_selected_block;
        if (group2 >= 0 && group2 < (int)PLC_MODEL_BLOCKS) {
            PlcSlot *x2 = slot_at(0, (uint8_t)group2, 0, 0);
            PlcSlot *x3 = slot_at(0, (uint8_t)group2, 1, 0);

            if (x2 != NULL) {
                x2->device = PLC_DEV_X;
                x2->address = 2;
            }
            if (x3 != NULL) {
                x3->device = PLC_DEV_X;
                x3->address = 3;
            }
        }
    }
    /* Put one contact on the bottom row so the check exercises a real
     * fourth-row element, not just an empty branch. */
    smoke_place(0, (uint8_t)root, 1, 0, 0);
    {
        PlcSlot *bottom = slot_at(0, (uint8_t)root, 1, 0);

        if (bottom != NULL) {
            bottom->device = PLC_DEV_M;
            bottom->address = 0;
        }
    }
    smoke_coil(0);
    rebuild_canvas();

    (void)plc_layout_rung(&g_rungs[0], &layout);
    rows_ok = layout.rows == 4u && layout.cell_count == 5u;
    stack_ok = g_rung_y[1] - g_rung_y[0] == 4 * ROW_H + RUNG_GAP;

    for (i = 0; i < (int)layout.cell_count; ++i) {
        const PlcLayoutCell *cell = &layout.cells[i];

        if (cell->cell.device == PLC_DEV_M && cell->cell.address == 0u) {
            int y = (int)lv_obj_get_style_y(g_cell_objs[0][i], 0);
            int expected = g_rung_y[0] + 3 * ROW_H + 1;

            cell_ok = (y == expected);
        }
    }

    memset(&project, 0, sizeof(project));
    project_build_from_rungs(&project);
    log = fopen("/tmp/plc_render.log", "w");
    if (log != NULL) {
        fprintf(log,
                "rows=%u cells=%u blocks=%u y0=%d y1=%d stack=%d rows_ok=%d "
                "cell_ok=%d\n",
                (unsigned)layout.rows, (unsigned)layout.cell_count,
                (unsigned)layout.block_count, g_rung_y[0], g_rung_y[1],
                stack_ok, rows_ok, cell_ok);
        fclose(log);
    }
    if (!rows_ok) {
        set_status("RENDER FAIL: expected 4 rows, got %u (cells %u)",
                   (unsigned)layout.rows, (unsigned)layout.cell_count);
    } else if (!stack_ok) {
        set_status("RENDER FAIL: next rung overlaps (y %d -> %d)",
                   g_rung_y[0], g_rung_y[1]);
    } else if (!cell_ok) {
        set_status("RENDER FAIL: bottom contact is not on row 4");
    } else {
        set_status("RENDER OK: 4 rows, rung 2 starts at %d", g_rung_y[1]);
    }
}

/* TIME entry check: the text box, the live keystroke mirror and the keyboard
 * apply/cancel path must all agree with the compiled IL. Uses the same
 * callbacks the touch UI uses, so no touch event is needed on the bench. */
static void time_smoke_cb(lv_timer_t *timer)
{
    PlcProject project;
    PlcProgram program;
    PlcMemory memory;
    PlcRuntime runtime;
    PlcDiagnostic diag;
    char source[4096];
    char il_line[64];
    int root;
    int bad = 0;
    int compiled_ms = -1;
    int hidden_ok;
    int typed_ok;
    int cancel_ok;
    FILE *log;

    lv_timer_delete(timer);
    reset_rungs();
    root = smoke_root(0);
    smoke_place(0, (uint8_t)root, 0, 0, 0); /* X0 */
    select_slot(0, PLC_NO_BLOCK, 0, 0, 1);
    apply_tool(TOOL_TON);
    g_rungs[0].coil_device = PLC_DEV_T;
    g_rungs[0].coil_address = 0;

    /* Second rung reads the timer bit and drives Y0. */
    root = smoke_root(1);
    smoke_place(1, (uint8_t)root, 0, 0, 0);
    if (root >= 0) {
        PlcSlot *contact = slot_at(1, (uint8_t)root, 0, 0);

        if (contact != NULL) {
            contact->device = PLC_DEV_T;
            contact->address = 0;
        }
    }
    select_slot(1, PLC_NO_BLOCK, 0, 0, 1);
    apply_tool(TOOL_OUT);
    g_rungs[1].coil_device = PLC_DEV_Y;
    g_rungs[1].coil_address = 0;

    /* Hidden for a non-TON selection, shown for the timer output. */
    select_slot(0, PLC_NO_BLOCK, 0, 0, 0);
    hidden_ok = lv_obj_has_flag(g_time_ta, LV_OBJ_FLAG_HIDDEN) != 0;
    select_slot(0, PLC_NO_BLOCK, 0, 0, 1);
    hidden_ok = hidden_ok &&
                !lv_obj_has_flag(g_time_ta, LV_OBJ_FLAG_HIDDEN) &&
                strcmp(lv_textarea_get_text(g_time_ta), "1000") == 0;

    /* Type 2500 through the same callback the keyboard drives. */
    g_time_edit_rung = 0;
    g_time_edit_backup = g_rungs[0].coil_time_ms;
    lv_textarea_set_text(g_time_ta, "2500");
    typed_ok = g_rungs[0].coil_time_ms == 2500u;

    /* A partial value must not corrupt the model. */
    lv_textarea_set_text(g_time_ta, "");
    typed_ok = typed_ok && g_rungs[0].coil_time_ms == 2500u;
    lv_textarea_set_text(g_time_ta, "0");
    typed_ok = typed_ok && g_rungs[0].coil_time_ms == 2500u;

    /* Cancel restores the value captured when the editor opened. */
    lv_textarea_set_text(g_time_ta, "9000");
    time_input_finish(0);
    cancel_ok = g_rungs[0].coil_time_ms == 1000u;
    g_time_edit_rung = -1;

    /* Apply keeps the typed value and the compile uses it. */
    g_time_edit_rung = 0;
    g_time_edit_backup = g_rungs[0].coil_time_ms;
    lv_textarea_set_text(g_time_ta, "2500");
    time_input_finish(1);
    g_time_edit_rung = -1;

    memset(&project, 0, sizeof(project));
    project_build_from_rungs(&project);
    memset(&diag, 0, sizeof(diag));
    if (plc_project_compile(&project, source, sizeof(source), &diag) != PLC_OK) {
        set_status("TIME FAIL: compile: %s", diag.message);
        return;
    }
    il_line[0] = '\0';
    {
        const char *found = strstr(source, "TON T0 ");

        if (found != NULL) {
            (void)snprintf(il_line, sizeof(il_line), "%.24s", found);
            compiled_ms = atoi(found + 7);
        }
    }

    /* Scan: X0 on, 2500 ms must not conduct Y0 before 2500 ms. */
    memset(&diag, 0, sizeof(diag));
    if (plc_program_parse(&program, source, &diag) != PLC_OK) {
        set_status("TIME FAIL: parse L%u: %s", (unsigned)diag.line,
                   diag.message);
        return;
    }
    plc_memory_init(&memory);
    plc_runtime_init(&runtime);
    plc_memory_set_bit(&memory, PLC_DEV_X, 0u, 1u);
    /* The first scan arms the timer, so the preset counts from 1000 ms. */
    (void)plc_scan(&program, &memory, &runtime, 1000u, &diag);
    (void)plc_scan(&program, &memory, &runtime, 3400u, &diag);
    if (plc_memory_get_bit(&memory, PLC_DEV_Y, 0u) != 0u) {
        ++bad;
    }
    (void)plc_scan(&program, &memory, &runtime, 3500u, &diag);
    if (plc_memory_get_bit(&memory, PLC_DEV_Y, 0u) == 0u) {
        ++bad;
    }

    if (!hidden_ok) {
        set_status("TIME FAIL: box visibility wrong");
    } else if (!typed_ok) {
        set_status("TIME FAIL: typing did not reach the model");
    } else if (!cancel_ok) {
        set_status("TIME FAIL: cancel did not restore");
    } else if (compiled_ms != 2500) {
        set_status("TIME FAIL: IL has '%s'", il_line);
    } else if (bad != 0) {
        set_status("TIME FAIL: TON preset not applied");
    }

    log = fopen("/tmp/plc_time.log", "w");
    if (log != NULL) {
        fprintf(log,
                "hidden_ok=%d typed_ok=%d cancel_ok=%d il_ms=%d bad=%d "
                "il='%s'\n",
                hidden_ok, typed_ok, cancel_ok, compiled_ms, bad, il_line);
        fclose(log);
    }
    if (hidden_ok && typed_ok && cancel_ok && compiled_ms == 2500 && bad == 0) {
        set_status("TIME OK: typed 2500 ms, IL 'TON T0 2500'");
    }
}

/* Blank-area click: a click past the last contact on the top row adds a
 * series contact after the parallel group; a click on row B starts that
 * branch. Both go through the same mapping the touch handler uses. */
static void blank_smoke_cb(lv_timer_t *timer)
{
    PlcSlot *series;
    PlcSlot *branch_b;
    int root;
    int total;
    FILE *log;

    lv_timer_delete(timer);
    reset_rungs();
    root = smoke_root(0);
    smoke_place(0, (uint8_t)root, 0, 0, 0);
    smoke_place(0, (uint8_t)root, 0, 1, 1);
    rebuild_canvas();

    (void)create_cell_at(CELL_X(4), g_rung_y[0] + ROW_H / 2);
    (void)create_cell_at(CELL_X(4), g_rung_y[0] + ROW_H + ROW_H / 2);

    series = slot_at(0, PLC_NO_BLOCK, 0, 1);
    branch_b = slot_at(0, (uint8_t)root, 1, 0);
    total = (int)plc_rung_contact_count(&g_rungs[0]);
    log = fopen("/tmp/plc_blank.log", "w");
    if (log != NULL) {
        fprintf(log,
                "total=%d series=%d branch_b=%d rows=%u\n",
                total,
                series != NULL ? (int)series->kind : -1,
                branch_b != NULL ? (int)branch_b->kind : -1,
                (unsigned)g_layouts[0].rows);
        fclose(log);
    }
    if (series != NULL && series->kind == PLC_SLOT_CONTACT &&
        branch_b != NULL && branch_b->kind == PLC_SLOT_CONTACT &&
        total == 4) {
        set_status("BLANK OK: blank clicks added 2 cells");
    } else {
        set_status("BLANK FAIL: total=%d series=%d b=%d", total,
                   series != NULL ? (int)series->kind : -1,
                   branch_b != NULL ? (int)branch_b->kind : -1);
    }
}

void plc_ui_shutdown(void)
{
    g_running = 0;
    /* Y4 must not stay enabled after the ladder editor is gone. */
    (void)pwm_output_set(0);
    pwm_ui_set_locked(0);
    unbind_hardware_io();
    if (g_sim_timer != NULL) {
        lv_timer_delete(g_sim_timer);
        g_sim_timer = NULL;
    }
    if (g_service != NULL) {
        plc_service_destroy(g_service);
        g_service = NULL;
    }
}
