#include "plc_io_hw.h"

/*
 * Pure mapping logic; see plc_io_hw.h for the contract.
 *
 * X slots occupy indices 0..PLC_IO_X_SLOTS-1, Y slots the rest. The image
 * index is the slot address (X3 -> 3, Y2 -> 2), which is exactly what
 * plc_io_slot_address() returns.
 */

static const PlcIoAssignment *slot_assignment(const PlcIoMap *map, int index)
{
    return &map->slots[index];
}

/* True when the slot is assigned and its function is plain GPIO. */
static int slot_is_gpio_output(const PlcIoAssignment *assign)
{
    const PlcIoFunctionDef *fn;

    if (assign->kind == PLC_IO_KIND_NONE || assign->pin < 0) {
        return 0;
    }
    fn = plc_io_function_at(assign->func);
    return fn != NULL && fn->function_id == PLC_IO_FUNC_ID_GPIO;
}

static int driver_ok(const PlcIoDriver *driver)
{
    return driver != NULL && driver->read_line != NULL &&
           driver->write_line != NULL;
}

int plc_io_hw_read_inputs(const PlcIoMap *map, const PlcIoDriver *driver,
                          uint8_t *x_image, size_t x_count)
{
    int i;

    if (map == NULL || x_image == NULL || !driver_ok(driver)) {
        return -1;
    }
    for (i = 0; i < (int)PLC_IO_X_SLOTS; ++i) {
        const PlcIoAssignment *assign = slot_assignment(map, i);
        const PlcIoPinDef *def;
        uint16_t address;
        int raw;

        if (assign->kind == PLC_IO_KIND_NONE || assign->pin < 0) {
            continue;
        }
        def = plc_io_pin_at(assign->pin);
        if (def == NULL) {
            continue;
        }
        address = plc_io_slot_address((PlcIoSlot)i);
        if (address >= x_count) {
            continue;
        }
        if (driver->read_line(driver->ctx, def->chip, def->line, &raw) != 0) {
            return -1;
        }
        x_image[address] =
            (uint8_t)((raw != 0 ? 1u : 0u) ^ (assign->invert != 0u ? 1u : 0u));
    }
    return 0;
}

int plc_io_hw_write_outputs(const PlcIoMap *map, const PlcIoDriver *driver,
                            const uint8_t *y_image, size_t y_count)
{
    int i;

    if (map == NULL || y_image == NULL || !driver_ok(driver)) {
        return -1;
    }
    for (i = (int)PLC_IO_X_SLOTS; i < (int)PLC_IO_SLOT_COUNT; ++i) {
        const PlcIoAssignment *assign = slot_assignment(map, i);
        const PlcIoPinDef *def;
        uint16_t address;
        int value;

        if (!slot_is_gpio_output(assign)) {
            continue;
        }
        def = plc_io_pin_at(assign->pin);
        if (def == NULL) {
            continue;
        }
        address = plc_io_slot_address((PlcIoSlot)i);
        if (address >= y_count) {
            continue;
        }
        value = (y_image[address] != 0u ? 1 : 0) ^
                (assign->invert != 0u ? 1 : 0);
        if (driver->write_line(driver->ctx, def->chip, def->line, value) != 0) {
            return -1;
        }
    }
    return 0;
}

int plc_io_hw_safe_off(const PlcIoMap *map, const PlcIoDriver *driver)
{
    int i;

    if (map == NULL || !driver_ok(driver)) {
        return -1;
    }
    for (i = (int)PLC_IO_X_SLOTS; i < (int)PLC_IO_SLOT_COUNT; ++i) {
        const PlcIoAssignment *assign = slot_assignment(map, i);
        const PlcIoPinDef *def;
        int level;

        if (!slot_is_gpio_output(assign)) {
            continue;
        }
        def = plc_io_pin_at(assign->pin);
        if (def == NULL) {
            continue;
        }
        /* "Off" is the logical 0 of the slot, not the physical 0 of the pin.
         * An inverted output keeps its load released by sitting high, so
         * writing a raw 0 here would switch it on — the exact opposite of a
         * safe state. */
        level = (assign->invert != 0u) ? 1 : 0;
        if (driver->write_line(driver->ctx, def->chip, def->line, level) != 0) {
            return -1;
        }
    }
    return 0;
}
