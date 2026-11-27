#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE 1
#endif

#include "plc_runtime.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int g_failures;

#define CHECK(expr)                                                          \
    do {                                                                     \
        if (!(expr)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
            ++g_failures;                                                    \
        }                                                                    \
    } while (0)

static void set_inputs(PlcService *service, uint8_t x0, uint8_t x1)
{
    uint8_t x[4] = {0, 0, 0, 0};

    x[0] = x0;
    x[1] = x1;
    plc_service_set_inputs(service, x, sizeof(x));
}

/* ---------- fake GPIO driver ---------- */

#define FAKE_MAX_LINES 8

typedef struct {
    int chip;
    int line;
    int value;
    int writes;
} FakeLine;

static FakeLine g_fake[FAKE_MAX_LINES];
static int g_fake_count;

static void fake_reset(void)
{
    memset(g_fake, 0, sizeof(g_fake));
    g_fake_count = 0;
}

static FakeLine *fake_line(int chip, int line)
{
    int i;

    for (i = 0; i < g_fake_count; ++i) {
        if (g_fake[i].chip == chip && g_fake[i].line == line) {
            return &g_fake[i];
        }
    }
    if (g_fake_count >= FAKE_MAX_LINES) {
        return NULL;
    }
    g_fake[g_fake_count].chip = chip;
    g_fake[g_fake_count].line = line;
    g_fake[g_fake_count].value = 0;
    g_fake[g_fake_count].writes = 0;
    return &g_fake[g_fake_count++];
}

static int fake_read(void *ctx, int chip, int line, int *value)
{
    FakeLine *entry = fake_line(chip, line);

    (void)ctx;
    if (entry == NULL) {
        return -1;
    }
    *value = entry->value;
    return 0;
}

static int fake_write(void *ctx, int chip, int line, int value)
{
    FakeLine *entry = fake_line(chip, line);

    (void)ctx;
    if (entry == NULL) {
        return -1;
    }
    entry->value = value;
    entry->writes++;
    return 0;
}

static void test_scan_thread_start_stop(void)
{
    PlcService *service = plc_service_create(10u);
    PlcProgram program;
    PlcDiagnostic diag;
    PlcSnapshot snap;
    PlcScanStats stats;

    CHECK(service != NULL);
    CHECK(plc_program_parse(&program, "LD X0\nOR Y0\nANI X1\nOUT Y0\n",
                            &diag) == PLC_OK);
    CHECK(plc_service_set_program(service, &program) == PLC_OK);
    CHECK(plc_service_start_thread(service) == PLC_OK);

    /* Not running yet: snapshot reports STOP and zero scan count. */
    plc_service_get_snapshot(service, &snap);
    CHECK(snap.running == 0u);
    CHECK(snap.scan_count == 0u);

    CHECK(plc_service_command(service, PLC_CMD_START) == PLC_OK);

    /* Let a few scans run, then drive the self-hold. */
    usleep(60000);
    set_inputs(service, 1u, 0u);
    usleep(60000);

    plc_service_get_snapshot(service, &snap);
    CHECK(snap.running == 1u);
    CHECK(snap.scan_count > 0u);
    CHECK(snap.y[0] == 1u);

    /* Release the start input: the self-hold keeps Y0 on. */
    set_inputs(service, 0u, 0u);
    usleep(60000);
    plc_service_get_snapshot(service, &snap);
    CHECK(snap.y[0] == 1u);

    /* Stop input resets the output. */
    set_inputs(service, 0u, 1u);
    usleep(60000);
    plc_service_get_snapshot(service, &snap);
    CHECK(snap.y[0] == 0u);

    /* Read diagnostics while the run is still active. */
    plc_service_get_stats(service, &stats);
    CHECK(stats.scan_count > 0u);
    CHECK(stats.last_period_ms >= 10u);

    CHECK(plc_service_command(service, PLC_CMD_STOP) == PLC_OK);
    usleep(30000);
    plc_service_get_snapshot(service, &snap);
    CHECK(snap.running == 0u);
    CHECK(snap.scan_count == 0u);

    CHECK(plc_service_stop_thread(service) == PLC_OK);
    plc_service_destroy(service);
}

static void test_timer_via_thread(void)
{
    PlcService *service = plc_service_create(10u);
    PlcProgram program;
    PlcDiagnostic diag;
    PlcSnapshot snap;

    CHECK(service != NULL);
    CHECK(plc_program_parse(&program, "LD X0\nTON T0 100\nLD T0\nOUT Y0\n",
                            &diag) == PLC_OK);
    CHECK(plc_service_set_program(service, &program) == PLC_OK);
    CHECK(plc_service_start_thread(service) == PLC_OK);
    CHECK(plc_service_command(service, PLC_CMD_START) == PLC_OK);

    /* Hold X0 well past the 100 ms preset. */
    set_inputs(service, 1u, 0u);
    usleep(250000);

    plc_service_get_snapshot(service, &snap);
    CHECK(snap.t[0] == 1u);
    CHECK(snap.y[0] == 1u);

    CHECK(plc_service_command(service, PLC_CMD_STOP) == PLC_OK);
    usleep(30000);
    plc_service_get_snapshot(service, &snap);
    CHECK(snap.t[0] == 0u);

    CHECK(plc_service_stop_thread(service) == PLC_OK);
    plc_service_destroy(service);
}

static void test_program_replaced_before_start(void)
{
    PlcService *service = plc_service_create(10u);
    PlcProgram first;
    PlcProgram second;
    PlcDiagnostic diag;
    PlcSnapshot snap;

    CHECK(service != NULL);
    CHECK(plc_program_parse(&first, "LD X0\nOUT Y0\n", &diag) == PLC_OK);
    CHECK(plc_program_parse(&second, "LD X1\nOUT Y1\n", &diag) == PLC_OK);

    CHECK(plc_service_set_program(service, &first) == PLC_OK);
    CHECK(plc_service_set_program(service, &second) == PLC_OK);
    CHECK(plc_service_start_thread(service) == PLC_OK);
    CHECK(plc_service_command(service, PLC_CMD_START) == PLC_OK);

    /* Both inputs on: if the second program won, Y0 stays off and Y1 is on. */
    set_inputs(service, 1u, 1u);
    usleep(80000);

    plc_service_get_snapshot(service, &snap);
    CHECK(snap.y[0] == 0u);
    CHECK(snap.y[1] == 1u);

    CHECK(plc_service_command(service, PLC_CMD_STOP) == PLC_OK);
    usleep(30000);
    CHECK(plc_service_stop_thread(service) == PLC_OK);
    plc_service_destroy(service);
}

static void test_scan_period_is_respected(void)
{
    PlcService *service = plc_service_create(20u);
    PlcProgram program;
    PlcDiagnostic diag;
    PlcScanStats stats;

    CHECK(service != NULL);
    CHECK(plc_program_parse(&program, "LD M8000\nOUT Y0\n", &diag) == PLC_OK);
    CHECK(plc_service_set_program(service, &program) == PLC_OK);
    CHECK(plc_service_start_thread(service) == PLC_OK);
    CHECK(plc_service_command(service, PLC_CMD_START) == PLC_OK);

    usleep(400000);
    plc_service_get_stats(service, &stats);

    /* The host scheduler can starve the scan thread under load, so only check
     * that scanning happened and that the period is not shorter than the
     * configured 20 ms. The measurement truncates to whole milliseconds, so a
     * correct 20 ms period can read as 19 ms; allow that one-ms rounding. */
    CHECK(stats.scan_count > 0u);
    CHECK(stats.scan_count <= 60u);
    CHECK(stats.last_period_ms >= 19u);

    CHECK(plc_service_command(service, PLC_CMD_STOP) == PLC_OK);
    usleep(30000);
    CHECK(plc_service_stop_thread(service) == PLC_OK);
    plc_service_destroy(service);
}

/* The monitor snapshot must publish the TON countdown, because the UI has no
 * other way to read it: the live runtime belongs to the scan thread. */
static void test_timer_countdown_in_snapshot(void)
{
    PlcService *service = plc_service_create(10u);
    PlcProgram program;
    PlcDiagnostic diag;
    PlcSnapshot snap;
    uint32_t first_et;
    uint32_t second_et;
    size_t i;

    CHECK(service != NULL);
    CHECK(plc_program_parse(&program, "LD X0\nTON T0 1000\nOUT Y0\n",
                            &diag) == PLC_OK);
    CHECK(plc_service_set_program(service, &program) == PLC_OK);
    CHECK(plc_service_start_thread(service) == PLC_OK);

    /* Before RUN nothing counts: the snapshot reports zeroed timers. */
    plc_service_get_snapshot(service, &snap);
    CHECK(snap.timers[0].preset_ms == 0u);
    CHECK(snap.timers[0].et_ms == 0u);
    CHECK(snap.timers[0].started == 0u);
    CHECK(snap.timers[0].done == 0u);

    CHECK(plc_service_command(service, PLC_CMD_START) == PLC_OK);

    /* Rung false: the preset is published, the countdown stays at zero. */
    set_inputs(service, 0u, 0u);
    usleep(80000);
    plc_service_get_snapshot(service, &snap);
    CHECK(snap.timers[0].preset_ms == 1000u);
    CHECK(snap.timers[0].started == 0u);
    CHECK(snap.timers[0].et_ms == 0u);

    /* Rung true: elapsed time grows with the preset fixed. */
    set_inputs(service, 1u, 0u);
    usleep(120000);
    plc_service_get_snapshot(service, &snap);
    CHECK(snap.timers[0].preset_ms == 1000u);
    CHECK(snap.timers[0].started == 1u);
    CHECK(snap.timers[0].done == 0u);
    CHECK(snap.timers[0].et_ms > 0u);
    CHECK(snap.timers[0].et_ms < 1000u);
    first_et = snap.timers[0].et_ms;

    usleep(120000);
    plc_service_get_snapshot(service, &snap);
    CHECK(snap.timers[0].done == 0u);
    second_et = snap.timers[0].et_ms;
    CHECK(second_et > first_et);
    CHECK(snap.t[0] == 0u);

    /* Past the preset: done, and elapsed clamps to the preset so the UI can
     * subtract without underflow. */
    usleep(900000);
    plc_service_get_snapshot(service, &snap);
    CHECK(snap.timers[0].done == 1u);
    CHECK(snap.timers[0].et_ms == 1000u);
    CHECK(snap.t[0] == 1u);

    /* Rung false again re-arms the timer and drops elapsed to zero. */
    set_inputs(service, 0u, 0u);
    usleep(80000);
    plc_service_get_snapshot(service, &snap);
    CHECK(snap.timers[0].started == 0u);
    CHECK(snap.timers[0].et_ms == 0u);

    /* STOP clears the published timers. */
    set_inputs(service, 1u, 0u);
    usleep(80000);
    CHECK(plc_service_command(service, PLC_CMD_STOP) == PLC_OK);
    usleep(40000);
    plc_service_get_snapshot(service, &snap);
    CHECK(snap.running == 0u);
    for (i = 0; i < PLC_T_COUNT; ++i) {
        CHECK(snap.timers[i].preset_ms == 0u);
        CHECK(snap.timers[i].et_ms == 0u);
        CHECK(snap.timers[i].done == 0u);
    }
    CHECK(snap.t[0] == 0u);

    CHECK(plc_service_stop_thread(service) == PLC_OK);
    plc_service_destroy(service);
}

/* Hardware I/O must feed the scan image: X comes from the driver, Y is written
 * back with invert applied, and STOP forces the pins low. */
static void test_hardware_io_maps_and_inverts(void)
{
    PlcService *service = plc_service_create(10u);
    PlcProgram program;
    PlcDiagnostic diag;
    PlcIoMap map;
    PlcIoDriver driver = {NULL, fake_read, fake_write};
    const PlcIoPinDef *x0_def;
    const PlcIoPinDef *y0_def;
    const PlcIoPinDef *y1_def;
    FakeLine *line;
    int x0 = plc_io_pin_index_by_name("GPIO0_A0");
    int y0 = plc_io_pin_index_by_name("GPIO0_A3");
    int y1 = plc_io_pin_index_by_name("GPIO0_A6");

    CHECK(service != NULL);
    CHECK(x0 >= 0 && y0 >= 0 && y1 >= 0);
    if (x0 < 0 || y0 < 0 || y1 < 0) {
        plc_service_destroy(service);
        return;
    }
    x0_def = plc_io_pin_at(x0);
    y0_def = plc_io_pin_at(y0);
    y1_def = plc_io_pin_at(y1);

    fake_reset();
    line = fake_line(x0_def->chip, x0_def->line);
    CHECK(line != NULL);
    if (line != NULL) {
        line->value = 1; /* X0 reads high from hardware */
    }

    plc_io_map_init(&map);
    CHECK(plc_io_map_set(&map, PLC_IO_SLOT_X0, x0, -1, &diag) == PLC_OK);
    CHECK(plc_io_map_set(&map, PLC_IO_SLOT_Y0, y0, -1, &diag) == PLC_OK);
    CHECK(plc_io_map_set(&map, PLC_IO_SLOT_Y1, y1, -1, &diag) == PLC_OK);
    map.slots[PLC_IO_SLOT_Y1].invert = 1u;

    CHECK(plc_program_parse(&program, "LD X0\nOUT Y0\nLD X0\nOUT Y1\n",
                            &diag) == PLC_OK);
    CHECK(plc_service_set_program(service, &program) == PLC_OK);
    CHECK(plc_service_set_io(service, &map, &driver) == PLC_OK);
    CHECK(plc_service_start_thread(service) == PLC_OK);
    CHECK(plc_service_command(service, PLC_CMD_START) == PLC_OK);

    usleep(80000);

    line = fake_line(y0_def->chip, y0_def->line);
    CHECK(line != NULL);
    CHECK(line->writes > 0);
    CHECK(line->value == 1); /* Y0 on, not inverted */

    line = fake_line(y1_def->chip, y1_def->line);
    CHECK(line != NULL);
    CHECK(line->writes > 0);
    CHECK(line->value == 0); /* Y1 on but inverted */

    /* STOP drives every mapped output to its safe level, which for an
     * inverted slot is the *high* pin level: driving it low is exactly what
     * energises the external circuit. */
    CHECK(plc_service_command(service, PLC_CMD_STOP) == PLC_OK);
    usleep(40000);
    line = fake_line(y0_def->chip, y0_def->line);
    CHECK(line != NULL);
    CHECK(line->value == 0);
    line = fake_line(y1_def->chip, y1_def->line);
    CHECK(line != NULL);
    CHECK(line->value == 1);

    plc_service_clear_io(service);
    CHECK(plc_service_stop_thread(service) == PLC_OK);
    plc_service_destroy(service);
}

/* Detaching the driver must not leave an output energised. */
static void test_clear_io_safe_offs(void)
{
    PlcService *service = plc_service_create(10u);
    PlcProgram program;
    PlcDiagnostic diag;
    PlcIoMap map;
    PlcIoDriver driver = {NULL, fake_read, fake_write};
    const PlcIoPinDef *y2_def;
    FakeLine *line;
    int y2 = plc_io_pin_index_by_name("GPIO0_B5");

    CHECK(service != NULL);
    CHECK(y2 >= 0);
    if (y2 < 0) {
        plc_service_destroy(service);
        return;
    }
    y2_def = plc_io_pin_at(y2);

    fake_reset();
    plc_io_map_init(&map);
    CHECK(plc_io_map_set(&map, PLC_IO_SLOT_Y2, y2, -1, &diag) == PLC_OK);

    /* M8000 is always on, so Y2 is forced on every scan. */
    CHECK(plc_program_parse(&program, "LD M8000\nOUT Y2\n", &diag) == PLC_OK);
    CHECK(plc_service_set_program(service, &program) == PLC_OK);
    CHECK(plc_service_set_io(service, &map, &driver) == PLC_OK);
    CHECK(plc_service_start_thread(service) == PLC_OK);
    CHECK(plc_service_command(service, PLC_CMD_START) == PLC_OK);

    usleep(60000);
    line = fake_line(y2_def->chip, y2_def->line);
    CHECK(line != NULL);
    if (line != NULL) {
        CHECK(line->value == 1);
    }

    plc_service_clear_io(service);
    line = fake_line(y2_def->chip, y2_def->line);
    CHECK(line != NULL);
    if (line != NULL) {
        CHECK(line->value == 0);
    }

    CHECK(plc_service_command(service, PLC_CMD_STOP) == PLC_OK);
    usleep(30000);
    CHECK(plc_service_stop_thread(service) == PLC_OK);
    plc_service_destroy(service);
}

int main(void)
{
    test_scan_thread_start_stop();
    test_timer_via_thread();
    test_timer_countdown_in_snapshot();
    test_program_replaced_before_start();
    test_scan_period_is_respected();
    test_hardware_io_maps_and_inverts();
    test_clear_io_safe_offs();

    if (g_failures != 0) {
        fprintf(stderr, "%d scan-thread test(s) failed\n", g_failures);
        return 1;
    }
    printf("all scan-thread tests passed\n");
    return 0;
}
