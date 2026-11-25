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

int main(void)
{
    test_scan_thread_start_stop();
    test_timer_via_thread();
    test_timer_countdown_in_snapshot();
    test_program_replaced_before_start();
    test_scan_period_is_respected();

    if (g_failures != 0) {
        fprintf(stderr, "%d scan-thread test(s) failed\n", g_failures);
        return 1;
    }
    printf("all scan-thread tests passed\n");
    return 0;
}
