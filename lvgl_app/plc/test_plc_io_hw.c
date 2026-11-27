#include "plc_io_hw.h"

#include <stdio.h>
#include <string.h>

static int g_failures;

#define CHECK(expr)                                                          \
    do {                                                                     \
        if (!(expr)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
            ++g_failures;                                                    \
        }                                                                    \
    } while (0)

/* ---------- fake driver ---------- */

#define MAX_LINES 32

typedef struct {
    int chip;
    int line;
    int value;
    int writes;
} FakeLine;

static FakeLine g_lines[MAX_LINES];
static int g_line_count;

static void fake_reset(void)
{
    memset(g_lines, 0, sizeof(g_lines));
    g_line_count = 0;
}

static int fake_index(int chip, int line)
{
    int i;

    for (i = 0; i < g_line_count; ++i) {
        if (g_lines[i].chip == chip && g_lines[i].line == line) {
            return i;
        }
    }
    return -1;
}

static FakeLine *fake_get(int chip, int line, int create)
{
    int index = fake_index(chip, line);

    if (index >= 0) {
        return &g_lines[index];
    }
    if (!create || g_line_count >= MAX_LINES) {
        return NULL;
    }
    g_lines[g_line_count].chip = chip;
    g_lines[g_line_count].line = line;
    g_lines[g_line_count].value = 0;
    g_lines[g_line_count].writes = 0;
    return &g_lines[g_line_count++];
}

static int fake_read(void *ctx, int chip, int line, int *value)
{
    FakeLine *entry;

    (void)ctx;
    entry = fake_get(chip, line, 0);
    if (entry == NULL) {
        return -1;
    }
    *value = entry->value;
    return 0;
}

static int fake_write(void *ctx, int chip, int line, int value)
{
    FakeLine *entry;

    (void)ctx;
    entry = fake_get(chip, line, 1);
    if (entry == NULL) {
        return -1;
    }
    entry->value = value;
    entry->writes++;
    return 0;
}

static PlcIoDriver g_driver = {NULL, fake_read, fake_write};

static void fake_force(int chip, int line, int value)
{
    FakeLine *entry = fake_get(chip, line, 1);

    if (entry != NULL) {
        entry->value = value;
    }
}

/* ---------- helpers ---------- */

static void pin_place(PlcIoMap *map, PlcIoSlot slot, const char *name)
{
    PlcDiagnostic diag;
    int pin = plc_io_pin_index_by_name(name);

    CHECK(pin >= 0);
    CHECK(plc_io_map_set(map, slot, pin, -1, &diag) == PLC_OK);
}

static int pin_chip(const char *name)
{
    return plc_io_pin_at(plc_io_pin_index_by_name(name))->chip;
}

static int pin_line(const char *name)
{
    return plc_io_pin_at(plc_io_pin_index_by_name(name))->line;
}

/* ---------- tests ---------- */

static void test_read_inputs_maps_and_inverts(void)
{
    PlcIoMap map;
    uint8_t x[PLC_X_COUNT];

    memset(x, 0, sizeof(x));
    fake_reset();
    plc_io_map_init(&map);
    pin_place(&map, PLC_IO_SLOT_X0, "GPIO0_A0");
    pin_place(&map, PLC_IO_SLOT_X3, "RM_IO1");
    map.slots[PLC_IO_SLOT_X3].invert = 1u;

    fake_force(pin_chip("GPIO0_A0"), pin_line("GPIO0_A0"), 1);
    fake_force(pin_chip("RM_IO1"), pin_line("RM_IO1"), 0);

    CHECK(plc_io_hw_read_inputs(&map, &g_driver, x, sizeof(x)) == 0);
    CHECK(x[0] == 1u);
    CHECK(x[3] == 1u); /* raw 0, inverted -> 1 */
    CHECK(x[1] == 0u); /* unassigned slot untouched */
    CHECK(x[2] == 0u);
}

static void test_write_outputs_maps_and_inverts(void)
{
    PlcIoMap map;
    uint8_t y[PLC_Y_COUNT];
    FakeLine *line;

    memset(y, 0, sizeof(y));
    y[0] = 1u;
    y[1] = 1u;
    fake_reset();
    plc_io_map_init(&map);
    pin_place(&map, PLC_IO_SLOT_Y0, "GPIO0_A3");
    pin_place(&map, PLC_IO_SLOT_Y1, "GPIO0_A6");
    map.slots[PLC_IO_SLOT_Y1].invert = 1u;

    CHECK(plc_io_hw_write_outputs(&map, &g_driver, y, sizeof(y)) == 0);

    line = fake_get(pin_chip("GPIO0_A3"), pin_line("GPIO0_A3"), 0);
    CHECK(line != NULL);
    CHECK(line->value == 1);
    CHECK(line->writes >= 1);

    line = fake_get(pin_chip("GPIO0_A6"), pin_line("GPIO0_A6"), 0);
    CHECK(line != NULL);
    CHECK(line->value == 0); /* 1 inverted */
    CHECK(line->writes >= 1);
}

static void test_pwm_function_is_not_driven(void)
{
    PlcIoMap map;
    PlcDiagnostic diag;
    uint8_t y[PLC_Y_COUNT];
    int rmio1 = plc_io_pin_index_by_name("RM_IO1");
    int pwm = plc_io_function_index_by_name("PWM0_CH1");

    memset(y, 0, sizeof(y));
    y[4] = 1u; /* Y4 */
    fake_reset();
    plc_io_map_init(&map);
    CHECK(rmio1 >= 0);
    CHECK(pwm >= 0);
    CHECK(plc_io_map_set(&map, PLC_IO_SLOT_Y4, rmio1, pwm, &diag) == PLC_OK);

    CHECK(plc_io_hw_write_outputs(&map, &g_driver, y, sizeof(y)) == 0);
    /* A PWM function is owned elsewhere; the GPIO driver must not touch it. */
    CHECK(fake_index(pin_chip("RM_IO1"), pin_line("RM_IO1")) == -1);
}

static void test_safe_off_uses_slot_polarity(void)
{
    PlcIoMap map;
    uint8_t y[PLC_Y_COUNT];
    FakeLine *line;

    memset(y, 0xFF, sizeof(y));
    fake_reset();
    plc_io_map_init(&map);
    pin_place(&map, PLC_IO_SLOT_Y0, "GPIO0_A3");
    pin_place(&map, PLC_IO_SLOT_Y2, "GPIO0_B5");
    map.slots[PLC_IO_SLOT_Y2].invert = 1u;

    CHECK(plc_io_hw_safe_off(&map, &g_driver) == 0);

    line = fake_get(pin_chip("GPIO0_A3"), pin_line("GPIO0_A3"), 0);
    CHECK(line != NULL);
    CHECK(line->value == 0);
    line = fake_get(pin_chip("GPIO0_B5"), pin_line("GPIO0_B5"), 0);
    CHECK(line != NULL);
    /* An inverted load is off when the pin sits high; forcing it low here
     * would switch the load on instead of releasing it. */
    CHECK(line->value == 1);
}

static void test_unassigned_y_not_written(void)
{
    PlcIoMap map;
    uint8_t y[PLC_Y_COUNT];

    memset(y, 0xFF, sizeof(y));
    fake_reset();
    plc_io_map_init(&map);

    CHECK(plc_io_hw_write_outputs(&map, &g_driver, y, sizeof(y)) == 0);
    CHECK(g_line_count == 0);
}

static void test_driver_error_propagates(void)
{
    PlcIoMap map;
    uint8_t x[PLC_X_COUNT];
    PlcIoDriver broken = {NULL, NULL, NULL};

    memset(x, 0, sizeof(x));
    plc_io_map_init(&map);
    pin_place(&map, PLC_IO_SLOT_X0, "GPIO0_A0");

    CHECK(plc_io_hw_read_inputs(&map, &broken, x, sizeof(x)) == -1);
}

static void test_null_arguments(void)
{
    PlcIoMap map;
    uint8_t x[PLC_X_COUNT];
    uint8_t y[PLC_Y_COUNT];

    plc_io_map_init(&map);
    CHECK(plc_io_hw_read_inputs(NULL, &g_driver, x, sizeof(x)) == -1);
    CHECK(plc_io_hw_read_inputs(&map, NULL, x, sizeof(x)) == -1);
    CHECK(plc_io_hw_read_inputs(&map, &g_driver, NULL, sizeof(x)) == -1);
    CHECK(plc_io_hw_write_outputs(NULL, &g_driver, y, sizeof(y)) == -1);
    CHECK(plc_io_hw_write_outputs(&map, NULL, y, sizeof(y)) == -1);
    CHECK(plc_io_hw_write_outputs(&map, &g_driver, NULL, sizeof(y)) == -1);
    CHECK(plc_io_hw_safe_off(NULL, &g_driver) == -1);
    CHECK(plc_io_hw_safe_off(&map, NULL) == -1);
}

int main(void)
{
    test_read_inputs_maps_and_inverts();
    test_write_outputs_maps_and_inverts();
    test_pwm_function_is_not_driven();
    test_safe_off_uses_slot_polarity();
    test_unassigned_y_not_written();
    test_driver_error_propagates();
    test_null_arguments();

    if (g_failures != 0) {
        fprintf(stderr, "%d io hw test(s) failed\n", g_failures);
        return 1;
    }
    printf("all io hw tests passed\n");
    return 0;
}
