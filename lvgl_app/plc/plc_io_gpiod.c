#include "plc_io_gpiod.h"

#include <time.h> /* struct timespec is used by gpiod.h */
#include <gpiod.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GPIOD_MAX_CHIPS 4
#define GPIOD_MAX_LINES 32

typedef struct {
    int number;
    struct gpiod_chip *chip;
} GpiodChip;

typedef struct {
    int chip;
    int line;
    struct gpiod_line *handle;
} GpiodLine;

struct PlcIoGpiod {
    GpiodChip chips[GPIOD_MAX_CHIPS];
    int chip_count;
    GpiodLine lines[GPIOD_MAX_LINES];
    int line_count;
};

static struct gpiod_chip *chip_get(PlcIoGpiod *gpio, int number)
{
    char path[32];
    struct gpiod_chip *chip;
    int i;

    for (i = 0; i < gpio->chip_count; ++i) {
        if (gpio->chips[i].number == number) {
            return gpio->chips[i].chip;
        }
    }
    if (gpio->chip_count >= GPIOD_MAX_CHIPS) {
        return NULL;
    }
    (void)snprintf(path, sizeof(path), "/dev/gpiochip%d", number);
    chip = gpiod_chip_open(path);
    if (chip == NULL) {
        return NULL;
    }
    gpio->chips[gpio->chip_count].number = number;
    gpio->chips[gpio->chip_count].chip = chip;
    gpio->chip_count++;
    return chip;
}

static struct gpiod_line *line_find(PlcIoGpiod *gpio, int chip, int line)
{
    int i;

    for (i = 0; i < gpio->line_count; ++i) {
        if (gpio->lines[i].chip == chip && gpio->lines[i].line == line) {
            return gpio->lines[i].handle;
        }
    }
    return NULL;
}

static int line_claim(PlcIoGpiod *gpio, int chip_number, int line_number,
                      int is_output)
{
    struct gpiod_chip *chip;
    struct gpiod_line *line;
    int rc;

    /* The same pin may appear once; the model rejects duplicates, but be
     * defensive so a malformed map cannot double-request a line. */
    if (line_find(gpio, chip_number, line_number) != NULL) {
        return 0;
    }
    if (gpio->line_count >= GPIOD_MAX_LINES) {
        return -1;
    }
    chip = chip_get(gpio, chip_number);
    if (chip == NULL) {
        return -1;
    }
    line = gpiod_chip_get_line(chip, (unsigned int)line_number);
    if (line == NULL) {
        return -1;
    }
    rc = is_output ? gpiod_line_request_output(line, "plc-io", 0) :
                     gpiod_line_request_input(line, "plc-io");
    if (rc != 0) {
        return -1;
    }
    gpio->lines[gpio->line_count].chip = chip_number;
    gpio->lines[gpio->line_count].line = line_number;
    gpio->lines[gpio->line_count].handle = line;
    gpio->line_count++;
    return 0;
}

PlcIoGpiod *plc_io_gpiod_create(const PlcIoMap *map)
{
    PlcIoGpiod *gpio;
    int i;

    if (map == NULL) {
        return NULL;
    }
    gpio = (PlcIoGpiod *)calloc(1, sizeof(*gpio));
    if (gpio == NULL) {
        return NULL;
    }

    for (i = 0; i < (int)PLC_IO_SLOT_COUNT; ++i) {
        const PlcIoAssignment *assign = &map->slots[i];
        const PlcIoFunctionDef *fn;
        const PlcIoPinDef *def;
        int is_output;

        if (assign->kind == PLC_IO_KIND_NONE || assign->pin < 0) {
            continue;
        }
        fn = plc_io_function_at(assign->func);
        if (fn == NULL || fn->function_id != PLC_IO_FUNC_ID_GPIO) {
            continue; /* PWM/multiplexed functions are not GPIO-owned */
        }
        def = plc_io_pin_at(assign->pin);
        if (def == NULL) {
            continue;
        }
        is_output = i >= (int)PLC_IO_X_SLOTS;
        if (line_claim(gpio, def->chip, def->line, is_output) != 0) {
            plc_io_gpiod_destroy(gpio);
            return NULL;
        }
    }
    return gpio;
}

void plc_io_gpiod_destroy(PlcIoGpiod *gpio)
{
    int i;

    if (gpio == NULL) {
        return;
    }
    for (i = 0; i < gpio->line_count; ++i) {
        if (gpio->lines[i].handle != NULL) {
            gpiod_line_release(gpio->lines[i].handle);
        }
    }
    for (i = 0; i < gpio->chip_count; ++i) {
        gpiod_chip_close(gpio->chips[i].chip);
    }
    free(gpio);
}

/* Slot index owning this line, or -1. */
static int slot_for_line(const PlcIoMap *map, int chip, int line)
{
    int i;

    for (i = 0; i < (int)PLC_IO_SLOT_COUNT; ++i) {
        const PlcIoAssignment *assign = &map->slots[i];
        const PlcIoPinDef *def;

        if (assign->kind == PLC_IO_KIND_NONE || assign->pin < 0) {
            continue;
        }
        def = plc_io_pin_at(assign->pin);
        if (def != NULL && (int)def->chip == chip && (int)def->line == line) {
            return i;
        }
    }
    return -1;
}

void plc_io_gpiod_release_unheld(PlcIoGpiod *gpio, const PlcIoMap *map)
{
    int i;

    if (gpio == NULL || map == NULL) {
        return;
    }
    for (i = 0; i < gpio->line_count; ++i) {
        int slot;

        if (gpio->lines[i].handle == NULL) {
            continue;
        }
        slot = slot_for_line(map, gpio->lines[i].chip, gpio->lines[i].line);
        if (slot < 0 || map->slots[slot].hold == 0u) {
            gpiod_line_release(gpio->lines[i].handle);
            gpio->lines[i].handle = NULL;
        }
    }
}

int plc_io_gpiod_has_held(const PlcIoGpiod *gpio)
{
    int i;

    if (gpio == NULL) {
        return 0;
    }
    for (i = 0; i < gpio->line_count; ++i) {
        if (gpio->lines[i].handle != NULL) {
            return 1;
        }
    }
    return 0;
}

static int gpiod_read(void *ctx, int chip, int line, int *value)
{
    PlcIoGpiod *gpio = (PlcIoGpiod *)ctx;
    struct gpiod_line *handle;
    int raw;

    if (gpio == NULL || value == NULL) {
        return -1;
    }
    handle = line_find(gpio, chip, line);
    if (handle == NULL) {
        return -1;
    }
    raw = gpiod_line_get_value(handle);
    if (raw < 0) {
        return -1;
    }
    *value = raw;
    return 0;
}

static int gpiod_write(void *ctx, int chip, int line, int value)
{
    PlcIoGpiod *gpio = (PlcIoGpiod *)ctx;
    struct gpiod_line *handle;

    if (gpio == NULL) {
        return -1;
    }
    handle = line_find(gpio, chip, line);
    if (handle == NULL) {
        return -1;
    }
    return gpiod_line_set_value(handle, value ? 1 : 0) == 0 ? 0 : -1;
}

PlcIoDriver plc_io_gpiod_driver(PlcIoGpiod *gpio)
{
    PlcIoDriver driver;

    driver.ctx = gpio;
    driver.read_line = gpio != NULL ? gpiod_read : NULL;
    driver.write_line = gpio != NULL ? gpiod_write : NULL;
    return driver;
}
