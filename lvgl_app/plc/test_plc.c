#include "plc.h"

#include <stdio.h>
#include <string.h>

static PlcProgram g_program;
static PlcMemory g_memory;
static PlcRuntime g_runtime;
static PlcDiagnostic g_diag;
static int g_failures;

#define CHECK(expr)                                                          \
    do {                                                                     \
        if (!(expr)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
            ++g_failures;                                                    \
        }                                                                    \
    } while (0)

static void print_diag(const char *prefix, PlcStatus status)
{
    fprintf(stderr, "%s: %s (line %u): %s\n", prefix,
            plc_status_text(status), (unsigned)g_diag.line, g_diag.message);
}

static int parse_ok(const char *source)
{
    PlcStatus status = plc_program_parse(&g_program, source, &g_diag);

    if (status != PLC_OK) {
        print_diag("parse", status);
        return 0;
    }
    plc_memory_init(&g_memory);
    plc_runtime_init(&g_runtime);
    return 1;
}

static int scan_ok(uint64_t now_ms)
{
    PlcStatus status = plc_scan(&g_program, &g_memory, &g_runtime, now_ms,
                                &g_diag);

    if (status != PLC_OK) {
        print_diag("scan", status);
        return 0;
    }
    return 1;
}

static void set_x(uint16_t address, uint8_t value)
{
    plc_memory_set_bit(&g_memory, PLC_DEV_X, address, value);
}

static uint8_t get_y(uint16_t address)
{
    return plc_memory_get_bit(&g_memory, PLC_DEV_Y, address);
}

static uint8_t get_m(uint16_t address)
{
    return plc_memory_get_bit(&g_memory, PLC_DEV_M, address);
}

static void test_and_coil(void)
{
    unsigned mask;

    CHECK(parse_ok("LD X0\nAND X1\nOUT Y0\n"));
    for (mask = 0u; mask < 4u; ++mask) {
        set_x(0u, (uint8_t)(mask & 1u));
        set_x(1u, (uint8_t)((mask >> 1u) & 1u));
        CHECK(scan_ok(mask));
        CHECK(get_y(0u) == (mask == 3u ? 1u : 0u));
    }
}

static void test_parallel_or(void)
{
    unsigned mask;

    CHECK(parse_ok("LD X0\nOR X1\nOUT Y0\n"));
    for (mask = 0u; mask < 4u; ++mask) {
        set_x(0u, (uint8_t)(mask & 1u));
        set_x(1u, (uint8_t)((mask >> 1u) & 1u));
        CHECK(scan_ok(mask));
        CHECK(get_y(0u) == (mask != 0u ? 1u : 0u));
    }
}

static void test_self_hold(void)
{
    CHECK(parse_ok("LD X0\nOR Y0\nANI X1\nOUT Y0\n"));

    set_x(0u, 1u);
    set_x(1u, 0u);
    CHECK(scan_ok(0u));
    CHECK(get_y(0u) == 1u);

    set_x(0u, 0u);
    CHECK(scan_ok(10u));
    CHECK(get_y(0u) == 1u);

    set_x(1u, 1u);
    CHECK(scan_ok(20u));
    CHECK(get_y(0u) == 0u);

    set_x(1u, 0u);
    CHECK(scan_ok(30u));
    CHECK(get_y(0u) == 0u);

    set_x(0u, 1u);
    CHECK(scan_ok(40u));
    CHECK(get_y(0u) == 1u);
}

static void test_internal_relay(void)
{
    CHECK(parse_ok("LD X0\nOUT M10\nLD M10\nOUT Y0\n"));

    set_x(0u, 1u);
    CHECK(scan_ok(0u));
    CHECK(get_m(10u) == 1u);
    CHECK(get_y(0u) == 1u);

    set_x(0u, 0u);
    CHECK(scan_ok(10u));
    CHECK(get_m(10u) == 0u);
    CHECK(get_y(0u) == 0u);
}

static void test_set_reset(void)
{
    CHECK(parse_ok("LD X0\nSET Y0\nLD X1\nRST Y0\n"));

    set_x(0u, 1u);
    set_x(1u, 0u);
    CHECK(scan_ok(0u));
    CHECK(get_y(0u) == 1u);

    set_x(0u, 0u);
    CHECK(scan_ok(10u));
    CHECK(get_y(0u) == 1u);

    set_x(1u, 1u);
    CHECK(scan_ok(20u));
    CHECK(get_y(0u) == 0u);
}

static void test_block_or(void)
{
    unsigned mask;

    CHECK(parse_ok("LD X0\nAND X1\nLD X2\nAND X3\nORB\nOUT Y0\n"));
    for (mask = 0u; mask < 16u; ++mask) {
        set_x(0u, (uint8_t)(mask & 1u));
        set_x(1u, (uint8_t)((mask >> 1u) & 1u));
        set_x(2u, (uint8_t)((mask >> 2u) & 1u));
        set_x(3u, (uint8_t)((mask >> 3u) & 1u));
        CHECK(scan_ok(mask));
        CHECK(get_y(0u) ==
              ((((mask & 3u) == 3u) || ((mask & 12u) == 12u)) ? 1u : 0u));
    }
}

static void test_block_and(void)
{
    unsigned mask;

    CHECK(parse_ok("LD X0\nOR X1\nLD X2\nOR X3\nANB\nOUT Y0\n"));
    for (mask = 0u; mask < 16u; ++mask) {
        set_x(0u, (uint8_t)(mask & 1u));
        set_x(1u, (uint8_t)((mask >> 1u) & 1u));
        set_x(2u, (uint8_t)((mask >> 2u) & 1u));
        set_x(3u, (uint8_t)((mask >> 3u) & 1u));
        CHECK(scan_ok(mask));
        CHECK(get_y(0u) ==
              (((mask & 3u) != 0u && (mask & 12u) != 0u) ? 1u : 0u));
    }
}

static void test_mps_mpp(void)
{
    unsigned mask;

    CHECK(parse_ok("LD X0\nMPS\nAND X1\nOUT Y0\nMRD\nAND X2\nOUT Y1\n"
                   "MPP\nAND X3\nOUT Y2\n"));
    for (mask = 0u; mask < 16u; ++mask) {
        set_x(0u, (uint8_t)(mask & 1u));
        set_x(1u, (uint8_t)((mask >> 1u) & 1u));
        set_x(2u, (uint8_t)((mask >> 2u) & 1u));
        set_x(3u, (uint8_t)((mask >> 3u) & 1u));
        CHECK(scan_ok(mask));
        CHECK(get_y(0u) ==
              (((mask & 3u) == 3u) ? 1u : 0u));
        CHECK(get_y(1u) ==
              (((mask & 5u) == 5u) ? 1u : 0u));
        CHECK(get_y(2u) ==
              (((mask & 9u) == 9u) ? 1u : 0u));
    }
}

static void test_multiple_outputs(void)
{
    CHECK(parse_ok("LD X0\nOUT Y0\nOUT Y1\n"));

    set_x(0u, 1u);
    CHECK(scan_ok(0u));
    CHECK(get_y(0u) == 1u);
    CHECK(get_y(1u) == 1u);

    set_x(0u, 0u);
    CHECK(scan_ok(10u));
    CHECK(get_y(0u) == 0u);
    CHECK(get_y(1u) == 0u);
}

static void test_inverted_contacts(void)
{
    CHECK(parse_ok("LDI X0\nORI X1\nOUT Y0\n"));

    set_x(0u, 0u);
    set_x(1u, 0u);
    CHECK(scan_ok(0u));
    CHECK(get_y(0u) == 1u);

    set_x(0u, 1u);
    CHECK(scan_ok(10u));
    CHECK(get_y(0u) == 1u);

    set_x(1u, 1u);
    CHECK(scan_ok(20u));
    CHECK(get_y(0u) == 0u);

    set_x(0u, 0u);
    CHECK(scan_ok(30u));
    CHECK(get_y(0u) == 1u);
}

static void test_system_relays(void)
{
    CHECK(parse_ok("LD M8000\nOUT Y0\nLD M8013\nOUT Y1\n"));

    CHECK(scan_ok(0u));
    CHECK(get_y(0u) == 1u);
    CHECK(get_y(1u) == 0u);

    CHECK(scan_ok(499u));
    CHECK(get_y(1u) == 0u);

    CHECK(scan_ok(500u));
    CHECK(get_y(1u) == 1u);

    CHECK(scan_ok(999u));
    CHECK(get_y(1u) == 1u);

    CHECK(scan_ok(1000u));
    CHECK(get_y(1u) == 0u);

    CHECK(scan_ok(1500u));
    CHECK(get_y(1u) == 1u);
}

static void test_octal_address(void)
{
    CHECK(parse_ok("LD X10\nOUT Y0\n"));

    set_x(8u, 1u);
    set_x(10u, 0u);
    CHECK(scan_ok(0u));
    CHECK(get_y(0u) == 1u);

    set_x(8u, 0u);
    set_x(10u, 1u);
    CHECK(scan_ok(10u));
    CHECK(get_y(0u) == 0u);
}

static void test_end_stops_program(void)
{
    CHECK(parse_ok("LD X0\nOUT Y0\nEND\nLD X1\nOUT Y1\n"));

    set_x(0u, 1u);
    set_x(1u, 1u);
    CHECK(scan_ok(0u));
    CHECK(get_y(0u) == 1u);
    CHECK(get_y(1u) == 0u);
}

static void test_comments_and_bom(void)
{
    CHECK(parse_ok("\xEF\xBB\xBFLD X0 // input\r\n\r\nOUT Y0\r\n"));
    set_x(0u, 1u);
    CHECK(scan_ok(0u));
    CHECK(get_y(0u) == 1u);
}

static void test_duplicate_coil(void)
{
    PlcStatus status = plc_program_parse(
        &g_program, "LD X0\nOUT Y0\nLD X1\nOUT Y0\n", &g_diag);

    CHECK(status == PLC_ERR_DUPLICATE_COIL);
    CHECK(g_diag.line == 4u);
}

static void test_bad_octal(void)
{
    PlcStatus status = plc_program_parse(&g_program, "LD X8\nOUT Y0\n", &g_diag);

    CHECK(status == PLC_ERR_ADDRESS);
    CHECK(g_diag.line == 1u);
}

static void test_input_write_rejected(void)
{
    PlcStatus status = plc_program_parse(&g_program, "LD X0\nOUT X1\n", &g_diag);

    CHECK(status == PLC_ERR_ADDRESS);
}

static void test_unsupported_instruction(void)
{
    PlcStatus status = plc_program_parse(
        &g_program, "LD M8013\nMOV H401 D100\n", &g_diag);

    CHECK(status == PLC_ERR_UNSUPPORTED);
    CHECK(g_diag.line == 2u);
}

static void test_unclosed_block(void)
{
    CHECK(parse_ok("LD X0\nAND X1\nLD X2\nOUT Y0\n"));
    CHECK(plc_scan(&g_program, &g_memory, &g_runtime, 0u, &g_diag) ==
          PLC_ERR_STACK);
}

static void test_anb_without_block(void)
{
    CHECK(parse_ok("LD X0\nANB\nOUT Y0\n"));
    CHECK(plc_scan(&g_program, &g_memory, &g_runtime, 0u, &g_diag) ==
          PLC_ERR_STACK);
    CHECK(g_diag.line == 2u);
}

static void test_editor_demo_program(void)
{
    CHECK(parse_ok("LD X0\nSET Y0\nLD X1\nRST Y0\n"
                   "LD X2\nOUT Y1\nLDI X3\nOUT Y2\n"));

    set_x(3u, 0u);
    CHECK(scan_ok(0u));
    CHECK(get_y(0u) == 0u);
    CHECK(get_y(1u) == 0u);
    CHECK(get_y(2u) == 1u);

    set_x(0u, 1u);
    CHECK(scan_ok(10u));
    CHECK(get_y(0u) == 1u);

    set_x(0u, 0u);
    CHECK(scan_ok(20u));
    CHECK(get_y(0u) == 1u);

    set_x(1u, 1u);
    CHECK(scan_ok(30u));
    CHECK(get_y(0u) == 0u);

    set_x(2u, 1u);
    set_x(3u, 1u);
    CHECK(scan_ok(40u));
    CHECK(get_y(1u) == 1u);
    CHECK(get_y(2u) == 0u);
}

static void test_editor_parallel_demo(void)
{
    CHECK(parse_ok("LD X0\nSET Y0\nLD X1\nRST Y0\n"
                   "LD X2\nOUT Y1\nLDI X3\nOUT Y2\n"
                   "LD X0\nLD X1\nORB\nOUT Y3\n"));

    set_x(3u, 0u);
    CHECK(scan_ok(0u));
    CHECK(get_y(3u) == 0u);

    set_x(0u, 1u);
    CHECK(scan_ok(10u));
    CHECK(get_y(3u) == 1u);

    set_x(0u, 0u);
    set_x(1u, 1u);
    CHECK(scan_ok(20u));
    CHECK(get_y(3u) == 1u);

    set_x(1u, 0u);
    CHECK(scan_ok(30u));
    CHECK(get_y(3u) == 0u);
}

static void test_m8002_first_scan(void)
{
    CHECK(parse_ok("LD M8002\nOUT Y0\nLD M8003\nOUT Y1\n"));

    CHECK(scan_ok(0u));
    CHECK(get_y(0u) == 1u); /* M8002 is ON only on the first scan */
    CHECK(get_y(1u) == 0u);

    CHECK(scan_ok(20u));
    CHECK(get_y(0u) == 0u);
    CHECK(get_y(1u) == 1u);
}

static void test_ton_timing(void)
{
    CHECK(parse_ok("LD X0\nTON T0 100\nLD T0\nOUT Y0\n"));

    /* Input off: timer stays reset, output off. */
    set_x(0u, 0u);
    CHECK(scan_ok(0u));
    CHECK(get_y(0u) == 0u);
    CHECK(plc_timer_get_et_ms(&g_runtime, 0u) == 0u);

    /* Input on at t=0: timer starts and accumulates real elapsed time. */
    set_x(0u, 1u);
    CHECK(scan_ok(0u));
    CHECK(get_y(0u) == 0u);
    CHECK(plc_timer_get_et_ms(&g_runtime, 0u) == 0u);
    CHECK(plc_timer_get_preset_ms(&g_runtime, 0u) == 100u);

    CHECK(scan_ok(50u));
    CHECK(get_y(0u) == 0u);
    CHECK(plc_timer_get_et_ms(&g_runtime, 0u) == 50u);

    CHECK(scan_ok(100u));
    CHECK(get_y(0u) == 1u);
    CHECK(plc_timer_get_et_ms(&g_runtime, 0u) == 100u);

    /* Input held on: output stays on, ET holds at the preset value. */
    CHECK(scan_ok(200u));
    CHECK(get_y(0u) == 1u);
    CHECK(plc_timer_get_et_ms(&g_runtime, 0u) == 100u);

    /* Input off: timer resets and the output drops. */
    set_x(0u, 0u);
    CHECK(scan_ok(300u));
    CHECK(get_y(0u) == 0u);
    CHECK(plc_timer_get_et_ms(&g_runtime, 0u) == 0u);
}

static void test_ton_parse_errors(void)
{
    PlcStatus status;

    status = plc_program_parse(&g_program, "LD X0\nTON Y0 100\n", &g_diag);
    CHECK(status == PLC_ERR_OPERAND);

    status = plc_program_parse(&g_program, "LD X0\nTON T0\n", &g_diag);
    CHECK(status == PLC_ERR_OPERAND);

    status = plc_program_parse(&g_program, "LD X0\nTON T0 K1X\n", &g_diag);
    CHECK(status == PLC_ERR_OPERAND);

    status = plc_program_parse(&g_program, "LD X0\nTON T32 100\n", &g_diag);
    CHECK(status == PLC_ERR_ADDRESS);

    /* TMR is accepted as a TON alias. */
    CHECK(parse_ok("LD X0\nTMR T1 50\nLD T1\nOUT Y0\n"));
}

static void test_ton_requires_ld(void)
{
    CHECK(parse_ok("TON T0 100\n"));
    CHECK(plc_scan(&g_program, &g_memory, &g_runtime, 0u, &g_diag) ==
          PLC_ERR_LOGIC);
}

static void test_ton_preset_change(void)
{
    PlcStatus status;

    /* A timer that completed, then has its preset raised while the input
     * stays on, must drop its done bit until the new time elapses. */
    CHECK(parse_ok("LD X0\nTON T0 100\nLD T0\nOUT Y0\n"));

    set_x(0u, 1u);
    CHECK(scan_ok(0u));
    CHECK(scan_ok(100u));
    CHECK(get_y(0u) == 1u);

    status = plc_program_parse(&g_program, "LD X0\nTON T0 200\nLD T0\nOUT Y0\n",
                               &g_diag);
    CHECK(status == PLC_OK);

    CHECK(scan_ok(120u));
    CHECK(get_y(0u) == 0u);

    CHECK(scan_ok(200u));
    CHECK(get_y(0u) == 1u);
}

int main(void)
{
    test_and_coil();
    test_parallel_or();
    test_self_hold();
    test_internal_relay();
    test_set_reset();
    test_block_or();
    test_block_and();
    test_mps_mpp();
    test_multiple_outputs();
    test_inverted_contacts();
    test_system_relays();
    test_octal_address();
    test_end_stops_program();
    test_comments_and_bom();
    test_duplicate_coil();
    test_bad_octal();
    test_input_write_rejected();
    test_unsupported_instruction();
    test_unclosed_block();
    test_anb_without_block();
    test_editor_demo_program();
    test_editor_parallel_demo();
    test_m8002_first_scan();
    test_ton_timing();
    test_ton_parse_errors();
    test_ton_requires_ld();
    test_ton_preset_change();

    if (g_failures != 0) {
        fprintf(stderr, "%d test(s) failed\n", g_failures);
        return 1;
    }
    printf("all relay-core tests passed\n");
    return 0;
}
