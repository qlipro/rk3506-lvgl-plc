#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "plc_io_map.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "plc_json.h"

/*
 * Pin and function catalogues.
 *
 * Pin names and RM_IO numbers come from the HD-RK3506-EVB base board data
 * sheet (40-pin expansion header JP4). GPIO chip/line pairs follow the SoC
 * bank layout: GPIO<n>_<bank><index> is chip n, line bank*8+index, and the
 * pinctrl view on the board agrees ("pin 1 (gpio0-1)").
 *
 * Only pins actually wired to JP4 are marked on_header. Extending the header
 * later means adding rows here, not changing any logic.
 */
static const PlcIoPinDef k_pins[] = {
    /* name       default mux   rmio  rm_io chip line jp4 onboard */
    {"GPIO0_B3", "SAI1_SDI",    1u,   11u, 0u,  11u,  3u, 1u},
    {"GPIO0_B4", "SAI1_SDO0",   1u,   12u, 0u,  12u,  5u, 1u},
    {"GPIO0_B0", "SAI1_MCLK",   1u,    8u, 0u,   8u,  7u, 1u},
    {"GPIO0_C1", "UART1_TX",    1u,   17u, 0u,  17u,  8u, 1u},
    {"GPIO0_C0", "UART1_RX",    1u,   16u, 0u,  16u, 10u, 1u},
    {"GPIO0_B1", "SAI1_SCLK",   1u,    9u, 0u,   9u, 11u, 1u},
    {"GPIO0_A2", "UART2_TX",    1u,    2u, 0u,   2u, 12u, 1u},
    {"GPIO0_B2", "SAI1_LRCK",   1u,   10u, 0u,  10u, 13u, 1u},
    {"GPIO0_B5", "CAN1_TX",     1u,   13u, 0u,  13u, 15u, 1u},
    {"GPIO0_A0", "UART2_RX",    1u,    0u, 0u,   0u, 16u, 1u},
    {"GPIO0_B6", "UART3_TX",    1u,   14u, 0u,  14u, 18u, 1u},
    {"GPIO0_A3", "SPI0_MOSI",   1u,    3u, 0u,   3u, 19u, 1u},
    {"GPIO0_A6", "SPI0_MISO",   1u,    6u, 0u,   6u, 21u, 1u},
    {"GPIO0_B7", "UART3_RX",    1u,   15u, 0u,  15u, 22u, 1u},
    {"RM_IO1",   "SPI0_CLK",    1u,    1u, 0u,   1u, 23u, 1u}, /* GPIO0_A1 */
    {"GPIO0_A7", "SPI0_CSN0",   1u,    7u, 0u,   7u, 24u, 1u},
    {"GPIO0_C2", "CAN1_RX",     1u,   18u, 0u,  18u, 26u, 1u},
    {"GPIO1_B1", "I2C0_SDA",    1u,   24u, 1u,   9u, 27u, 1u},
    {"GPIO1_B2", "I2C0_SCL",    1u,   25u, 1u,  10u, 28u, 1u},
    {"GPIO0_C3", "CAN0_TX",     1u,   19u, 0u,  19u, 32u, 1u},
    {"GPIO0_C4", "CAN0_RX",     1u,   20u, 0u,  20u, 36u, 1u}
};

/*
 * Routable functions.
 *
 * Adding a PWM channel after the device tree exposes one is a single row
 * here: its function ID and the RM_IO that feeds it. Both this module and the
 * scanner iterate the table, so no other code changes.
 */
static const PlcIoFunctionDef k_functions[] = {
    {"GPIO",     PLC_IO_FUNC_ID_GPIO, PLC_IO_RM_IO_ANY, 1u},
    {"PWM0_CH1", 31u,                  1u,               1u},
    {"PWM0_CH2", 32u,                  29u,              1u}
};

static const char *const k_slot_names[PLC_IO_SLOT_COUNT] = {
    "X0", "X1", "X2", "X3", "Y0", "Y1", "Y2", "Y3", "Y4"
};

#define PIN_COUNT ((int)(sizeof(k_pins) / sizeof(k_pins[0])))
#define FUNCTION_COUNT ((int)(sizeof(k_functions) / sizeof(k_functions[0])))

static void set_diag(PlcDiagnostic *diag, PlcStatus status, const char *fmt,
                     ...)
{
    va_list args;

    if (diag == NULL) {
        return;
    }
    diag->status = status;
    diag->line = 0;
    va_start(args, fmt);
    (void)vsnprintf(diag->message, sizeof(diag->message), fmt, args);
    va_end(args);
}

int plc_io_pin_count(void)
{
    return PIN_COUNT;
}

const PlcIoPinDef *plc_io_pin_at(int index)
{
    if (index < 0 || index >= PIN_COUNT) {
        return NULL;
    }
    return &k_pins[index];
}

int plc_io_function_count(void)
{
    return FUNCTION_COUNT;
}

const PlcIoFunctionDef *plc_io_function_at(int index)
{
    if (index < 0 || index >= FUNCTION_COUNT) {
        return NULL;
    }
    return &k_functions[index];
}

int plc_io_pin_index_by_name(const char *name)
{
    int i;

    if (name == NULL) {
        return -1;
    }
    for (i = 0; i < PIN_COUNT; ++i) {
        if (strcmp(k_pins[i].name, name) == 0) {
            return i;
        }
    }
    return -1;
}

int plc_io_function_index_by_name(const char *name)
{
    int i;

    if (name == NULL) {
        return -1;
    }
    for (i = 0; i < FUNCTION_COUNT; ++i) {
        if (strcmp(k_functions[i].name, name) == 0) {
            return i;
        }
    }
    return -1;
}

const char *plc_io_slot_name(PlcIoSlot slot)
{
    if ((unsigned)slot >= PLC_IO_SLOT_COUNT) {
        return "?";
    }
    return k_slot_names[slot];
}

int plc_io_slot_is_fixed_only(PlcIoSlot slot)
{
    /* The board no longer has usable fixed-GPIO header pins: the GPIO1_*
     * candidates are muxed to DSMC and cannot drive the pad. Every slot now
     * accepts any routed (RM_IO) pin, so this is always false. */
    (void)slot;
    return 0;
}

PlcDevice plc_io_slot_device(PlcIoSlot slot)
{
    return (unsigned)slot < PLC_IO_X_SLOTS ? PLC_DEV_X : PLC_DEV_Y;
}

uint16_t plc_io_slot_address(PlcIoSlot slot)
{
    return (unsigned)slot < PLC_IO_X_SLOTS ?
               (uint16_t)slot :
               (uint16_t)((unsigned)slot - PLC_IO_X_SLOTS);
}

int plc_io_slot_for_device(PlcDevice device, uint16_t address)
{
    if (device == PLC_DEV_X && address < PLC_IO_X_SLOTS) {
        return (int)address;
    }
    if (device == PLC_DEV_Y && address < PLC_IO_Y_SLOTS) {
        return (int)(PLC_IO_X_SLOTS + address);
    }
    return -1;
}

int plc_io_legal_functions(PlcIoSlot slot, int pin, int *out, int max)
{
    const PlcIoPinDef *def;
    int written = 0;
    int i;

    if (out == NULL || max <= 0) {
        return 0;
    }
    def = plc_io_pin_at(pin);
    if (def == NULL) {
        return 0;
    }
    /* A fixed pin has exactly one function: plain GPIO. */
    if (!def->is_rm_io) {
        for (i = 0; i < FUNCTION_COUNT && written < max; ++i) {
            if (k_functions[i].function_id == PLC_IO_FUNC_ID_GPIO) {
                out[written++] = i;
            }
        }
        return written;
    }
    /* A fixed-only slot cannot use a routed pin at all. */
    if (plc_io_slot_is_fixed_only(slot)) {
        return 0;
    }
    for (i = 0; i < FUNCTION_COUNT && written < max; ++i) {
        if (k_functions[i].rm_io != PLC_IO_RM_IO_ANY &&
            k_functions[i].rm_io != def->rm_io) {
            continue;
        }
        out[written++] = i;
    }
    return written;
}

int plc_io_map_owner_of_pin(const PlcIoMap *map, int pin)
{
    int i;

    if (map == NULL || pin < 0) {
        return -1;
    }
    for (i = 0; i < (int)PLC_IO_SLOT_COUNT; ++i) {
        if (map->slots[i].kind != PLC_IO_KIND_NONE &&
            map->slots[i].pin == pin) {
            return i;
        }
    }
    return -1;
}

void plc_io_map_init(PlcIoMap *map)
{
    int i;

    if (map == NULL) {
        return;
    }
    memset(map, 0, sizeof(*map));
    map->version = PLC_IO_VERSION;
    for (i = 0; i < (int)PLC_IO_SLOT_COUNT; ++i) {
        map->slots[i].kind = PLC_IO_KIND_NONE;
        map->slots[i].pin = -1;
        map->slots[i].func = -1;
    }
}

void plc_io_map_clear(PlcIoMap *map, PlcIoSlot slot)
{
    if (map == NULL || (unsigned)slot >= PLC_IO_SLOT_COUNT) {
        return;
    }
    map->slots[slot].kind = PLC_IO_KIND_NONE;
    map->slots[slot].pin = -1;
    map->slots[slot].func = -1;
    map->slots[slot].invert = 0u;
    map->slots[slot].hold = 0u;
}

PlcStatus plc_io_map_set(PlcIoMap *map, PlcIoSlot slot, int pin, int func,
                         PlcDiagnostic *diag)
{
    const PlcIoPinDef *def;
    const PlcIoFunctionDef *fn;
    int legal[16];
    int legal_count;
    int owner;
    int i;
    int ok = 0;

    if (map == NULL) {
        return PLC_ERR_ARGUMENT;
    }
    if ((unsigned)slot >= PLC_IO_SLOT_COUNT) {
        set_diag(diag, PLC_ERR_ARGUMENT, "slot %d does not exist",
                 (int)slot);
        return PLC_ERR_ARGUMENT;
    }
    if (pin < 0) {
        plc_io_map_clear(map, slot);
        return PLC_OK;
    }

    def = plc_io_pin_at(pin);
    if (def == NULL) {
        set_diag(diag, PLC_ERR_ARGUMENT, "pin %d does not exist", pin);
        return PLC_ERR_ARGUMENT;
    }
    if (!def->on_header) {
        set_diag(diag, PLC_ERR_ARGUMENT, "%s is not on the expansion header",
                 def->name);
        return PLC_ERR_ARGUMENT;
    }
    if (plc_io_slot_is_fixed_only(slot) && def->is_rm_io) {
        set_diag(diag, PLC_ERR_ARGUMENT,
                 "%s only accepts fixed GPIO pins", plc_io_slot_name(slot));
        return PLC_ERR_ARGUMENT;
    }

    legal_count = plc_io_legal_functions(slot, pin, legal, 16);
    if (func < 0) {
        /* Default to plain GPIO when it is available, else the first one. */
        if (legal_count == 0) {
            set_diag(diag, PLC_ERR_ARGUMENT, "%s has no usable function",
                     def->name);
            return PLC_ERR_ARGUMENT;
        }
        func = legal[0];
    }
    for (i = 0; i < legal_count; ++i) {
        if (legal[i] == func) {
            ok = 1;
            break;
        }
    }
    if (!ok) {
        set_diag(diag, PLC_ERR_ARGUMENT, "%s cannot carry that function",
                 def->name);
        return PLC_ERR_ARGUMENT;
    }
    fn = plc_io_function_at(func);
    if (fn == NULL) {
        set_diag(diag, PLC_ERR_ARGUMENT, "function %d does not exist", func);
        return PLC_ERR_ARGUMENT;
    }

    owner = plc_io_map_owner_of_pin(map, pin);
    if (owner >= 0 && owner != (int)slot) {
        set_diag(diag, PLC_ERR_ARGUMENT, "%s is already used by %s",
                 def->name, plc_io_slot_name((PlcIoSlot)owner));
        return PLC_ERR_ARGUMENT;
    }

    {
        uint8_t invert = map->slots[slot].invert;
        uint8_t hold = map->slots[slot].hold;

        if (map->slots[slot].pin != pin) {
            invert = 0u; /* a new pin starts non-inverted */
            hold = 0u;   /* and unheld; both are properties of the wiring */
        }
        map->slots[slot].kind = def->is_rm_io ? PLC_IO_KIND_RM_IO :
                                                PLC_IO_KIND_FIXED;
        map->slots[slot].pin = (int16_t)pin;
        map->slots[slot].func = (int16_t)func;
        map->slots[slot].invert = invert;
        map->slots[slot].hold = hold;
    }
    return PLC_OK;
}

PlcStatus plc_io_map_validate(const PlcIoMap *map, PlcDiagnostic *diag)
{
    int i;
    int j;

    if (map == NULL) {
        return PLC_ERR_ARGUMENT;
    }
    if (map->version != PLC_IO_VERSION) {
        set_diag(diag, PLC_ERR_ARGUMENT, "unsupported io map version %u",
                 (unsigned)map->version);
        return PLC_ERR_ARGUMENT;
    }
    for (i = 0; i < (int)PLC_IO_SLOT_COUNT; ++i) {
        const PlcIoAssignment *slot = &map->slots[i];
        const PlcIoPinDef *def;
        const PlcIoFunctionDef *fn;

        if (slot->kind == PLC_IO_KIND_NONE) {
            if (slot->pin >= 0 || slot->func >= 0) {
                set_diag(diag, PLC_ERR_ARGUMENT,
                         "%s is empty but still names a pin",
                         plc_io_slot_name((PlcIoSlot)i));
                return PLC_ERR_ARGUMENT;
            }
            continue;
        }
        def = plc_io_pin_at(slot->pin);
        if (def == NULL || !def->on_header) {
            set_diag(diag, PLC_ERR_ARGUMENT, "%s has an invalid pin",
                     plc_io_slot_name((PlcIoSlot)i));
            return PLC_ERR_ARGUMENT;
        }
        if (slot->kind == PLC_IO_KIND_FIXED && def->is_rm_io) {
            set_diag(diag, PLC_ERR_ARGUMENT, "%s marks a routed pin fixed",
                     plc_io_slot_name((PlcIoSlot)i));
            return PLC_ERR_ARGUMENT;
        }
        if (slot->kind == PLC_IO_KIND_RM_IO && !def->is_rm_io) {
            set_diag(diag, PLC_ERR_ARGUMENT, "%s marks a fixed pin routed",
                     plc_io_slot_name((PlcIoSlot)i));
            return PLC_ERR_ARGUMENT;
        }
        if (plc_io_slot_is_fixed_only((PlcIoSlot)i) && def->is_rm_io) {
            set_diag(diag, PLC_ERR_ARGUMENT,
                     "%s cannot use a routed pin", plc_io_slot_name((PlcIoSlot)i));
            return PLC_ERR_ARGUMENT;
        }
        fn = plc_io_function_at(slot->func);
        if (fn == NULL) {
            set_diag(diag, PLC_ERR_ARGUMENT, "%s has an invalid function",
                     plc_io_slot_name((PlcIoSlot)i));
            return PLC_ERR_ARGUMENT;
        }
        if (fn->rm_io != PLC_IO_RM_IO_ANY && fn->rm_io != def->rm_io) {
            set_diag(diag, PLC_ERR_ARGUMENT, "%s cannot carry %s",
                     def->name, fn->name);
            return PLC_ERR_ARGUMENT;
        }
        if (!def->is_rm_io && fn->function_id != PLC_IO_FUNC_ID_GPIO) {
            set_diag(diag, PLC_ERR_ARGUMENT,
                     "%s is not routable and cannot carry %s", def->name,
                     fn->name);
            return PLC_ERR_ARGUMENT;
        }
        for (j = i + 1; j < (int)PLC_IO_SLOT_COUNT; ++j) {
            if (map->slots[j].kind != PLC_IO_KIND_NONE &&
                map->slots[j].pin == slot->pin) {
                set_diag(diag, PLC_ERR_ARGUMENT, "%s and %s share %s",
                         plc_io_slot_name((PlcIoSlot)i),
                         plc_io_slot_name((PlcIoSlot)j), def->name);
                return PLC_ERR_ARGUMENT;
            }
        }
    }
    return PLC_OK;
}

PlcStatus plc_io_map_to_json(const PlcIoMap *map, char *buffer,
                             size_t capacity, PlcDiagnostic *diag)
{
    PlcJsonValue *root;
    PlcJsonValue *slots;
    int i;
    int written;

    if (map == NULL || buffer == NULL || capacity == 0u) {
        return PLC_ERR_ARGUMENT;
    }
    if (plc_io_map_validate(map, diag) != PLC_OK) {
        return PLC_ERR_ARGUMENT;
    }

    root = plc_json_new_object();
    slots = plc_json_new_array();
    if (root == NULL || slots == NULL) {
        plc_json_free(root);
        plc_json_free(slots);
        set_diag(diag, PLC_ERR_PROGRAM_FULL, "out of memory");
        return PLC_ERR_PROGRAM_FULL;
    }
    plc_json_object_add(root, "format", plc_json_new_string(PLC_IO_FORMAT));
    plc_json_object_add(root, "version",
                        plc_json_new_number((double)PLC_IO_VERSION));

    for (i = 0; i < (int)PLC_IO_SLOT_COUNT; ++i) {
        const PlcIoAssignment *slot = &map->slots[i];
        const PlcIoPinDef *def;
        const PlcIoFunctionDef *fn;
        PlcJsonValue *entry;

        if (slot->kind == PLC_IO_KIND_NONE) {
            continue;
        }
        def = plc_io_pin_at(slot->pin);
        fn = plc_io_function_at(slot->func);
        if (def == NULL || fn == NULL) {
            continue;
        }
        entry = plc_json_new_object();
        if (entry == NULL) {
            plc_json_free(root);
            plc_json_free(slots);
            set_diag(diag, PLC_ERR_PROGRAM_FULL, "out of memory");
            return PLC_ERR_PROGRAM_FULL;
        }
        plc_json_object_add(entry, "slot",
                            plc_json_new_string(plc_io_slot_name((PlcIoSlot)i)));
        plc_json_object_add(entry, "pin", plc_json_new_string(def->name));
        plc_json_object_add(entry, "function",
                            plc_json_new_string(fn->name));
        plc_json_object_add(entry, "invert",
                            plc_json_new_number(slot->invert ? 1.0 : 0.0));
        plc_json_object_add(entry, "hold",
                            plc_json_new_number(slot->hold ? 1.0 : 0.0));
        plc_json_array_add(slots, entry);
    }
    plc_json_object_add(root, "slots", slots);

    written = plc_json_write(root, buffer, capacity);
    plc_json_free(root);
    if (written < 0) {
        set_diag(diag, PLC_ERR_OPERAND, "io map does not fit %zu bytes",
                 capacity);
        return PLC_ERR_OPERAND;
    }
    return PLC_OK;
}

static int slot_index_by_name(const char *name)
{
    int i;

    if (name == NULL) {
        return -1;
    }
    for (i = 0; i < (int)PLC_IO_SLOT_COUNT; ++i) {
        if (strcmp(k_slot_names[i], name) == 0) {
            return i;
        }
    }
    return -1;
}

PlcStatus plc_io_map_from_json(PlcIoMap *map, const char *text,
                               PlcDiagnostic *diag)
{
    PlcJsonValue *root;
    PlcJsonValue *slots;
    const char *format;
    double version;
    size_t count;
    size_t i;

    if (map == NULL || text == NULL) {
        return PLC_ERR_ARGUMENT;
    }
    root = plc_json_parse(text, diag);
    if (root == NULL) {
        return PLC_ERR_SYNTAX;
    }
    format = plc_json_get_string(plc_json_object_get(root, "format"));
    if (format == NULL || strcmp(format, PLC_IO_FORMAT) != 0) {
        plc_json_free(root);
        set_diag(diag, PLC_ERR_SYNTAX, "not an io map file");
        return PLC_ERR_SYNTAX;
    }
    version = plc_json_get_number(plc_json_object_get(root, "version"));
    if (version <= 0.0 || version > (double)PLC_IO_VERSION) {
        plc_json_free(root);
        set_diag(diag, PLC_ERR_SYNTAX, "unsupported io map version %.0f",
                 version);
        return PLC_ERR_SYNTAX;
    }

    plc_io_map_init(map);
    slots = plc_json_object_get(root, "slots");
    count = plc_json_array_size(slots);
    for (i = 0; i < count; ++i) {
        PlcJsonValue *entry = plc_json_array_at(slots, i);
        const char *slot_name;
        const char *pin_name;
        const char *func_name;
        int slot;
        int pin;
        int func;
        PlcStatus status;

        slot_name = plc_json_get_string(plc_json_object_get(entry, "slot"));
        pin_name = plc_json_get_string(plc_json_object_get(entry, "pin"));
        func_name = plc_json_get_string(plc_json_object_get(entry, "function"));
        slot = slot_index_by_name(slot_name);
        pin = plc_io_pin_index_by_name(pin_name);
        func = plc_io_function_index_by_name(func_name);
        if (slot < 0 || pin < 0 || func < 0) {
            plc_json_free(root);
            set_diag(diag, PLC_ERR_SYNTAX, "unknown slot, pin or function");
            return PLC_ERR_SYNTAX;
        }
        status = plc_io_map_set(map, (PlcIoSlot)slot, pin, func, diag);
        if (status != PLC_OK) {
            plc_json_free(root);
            return status;
        }
        map->slots[slot].invert =
            plc_json_get_number(plc_json_object_get(entry, "invert")) > 0.0 ?
                1u : 0u;
        map->slots[slot].hold =
            plc_json_get_number(plc_json_object_get(entry, "hold")) > 0.0 ?
                1u : 0u;
    }
    plc_json_free(root);

    return plc_io_map_validate(map, diag);
}
