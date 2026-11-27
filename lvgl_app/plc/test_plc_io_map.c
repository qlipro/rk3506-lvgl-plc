#include "plc_io_map.h"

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

static void test_slot_geometry(void)
{
    CHECK(PLC_IO_SLOT_COUNT == 9u);
    CHECK(plc_io_slot_device(PLC_IO_SLOT_X0) == PLC_DEV_X);
    CHECK(plc_io_slot_device(PLC_IO_SLOT_X3) == PLC_DEV_X);
    CHECK(plc_io_slot_device(PLC_IO_SLOT_Y0) == PLC_DEV_Y);
    CHECK(plc_io_slot_device(PLC_IO_SLOT_Y4) == PLC_DEV_Y);
    CHECK(plc_io_slot_address(PLC_IO_SLOT_X0) == 0u);
    CHECK(plc_io_slot_address(PLC_IO_SLOT_X3) == 3u);
    CHECK(plc_io_slot_address(PLC_IO_SLOT_Y0) == 0u);
    CHECK(plc_io_slot_address(PLC_IO_SLOT_Y4) == 4u);
    CHECK(plc_io_slot_for_device(PLC_DEV_X, 3u) == PLC_IO_SLOT_X3);
    CHECK(plc_io_slot_for_device(PLC_DEV_Y, 4u) == PLC_IO_SLOT_Y4);
    CHECK(plc_io_slot_for_device(PLC_DEV_X, 4u) == -1);
    CHECK(plc_io_slot_for_device(PLC_DEV_Y, 5u) == -1);
    CHECK(plc_io_slot_for_device(PLC_DEV_M, 0u) == -1);
    CHECK(strcmp(plc_io_slot_name(PLC_IO_SLOT_Y4), "Y4") == 0);
}

static void test_all_slots_take_rm_io(void)
{
    int pin_index;
    PlcIoMap map;
    PlcDiagnostic diag;

    CHECK(plc_io_slot_is_fixed_only(PLC_IO_SLOT_X0) == 0);
    CHECK(plc_io_slot_is_fixed_only(PLC_IO_SLOT_X3) == 0);
    CHECK(plc_io_slot_is_fixed_only(PLC_IO_SLOT_Y1) == 0);
    CHECK(plc_io_slot_is_fixed_only(PLC_IO_SLOT_Y2) == 0);
    CHECK(plc_io_slot_is_fixed_only(PLC_IO_SLOT_Y4) == 0);

    /* The DSMC-muxed fixed pins must no longer be selectable. */
    CHECK(plc_io_pin_index_by_name("GPIO1_B4") == -1);
    CHECK(plc_io_pin_index_by_name("GPIO1_C1") == -1);

    pin_index = plc_io_pin_index_by_name("GPIO0_B5");
    CHECK(pin_index >= 0);
    plc_io_map_init(&map);
    CHECK(plc_io_map_set(&map, PLC_IO_SLOT_X0, pin_index, -1, &diag) ==
          PLC_OK);
    CHECK(map.slots[PLC_IO_SLOT_X0].kind == PLC_IO_KIND_RM_IO);
    CHECK(map.slots[PLC_IO_SLOT_X0].invert == 0u);
}

static void test_duplicate_pin_rejected(void)
{
    PlcIoMap map;
    PlcDiagnostic diag;
    int pin = plc_io_pin_index_by_name("GPIO0_A3");

    CHECK(pin >= 0);
    plc_io_map_init(&map);
    CHECK(plc_io_map_set(&map, PLC_IO_SLOT_Y2, pin, -1, &diag) == PLC_OK);
    CHECK(plc_io_map_set(&map, PLC_IO_SLOT_Y3, pin, -1, &diag) ==
          PLC_ERR_ARGUMENT);
    CHECK(plc_io_map_owner_of_pin(&map, pin) == PLC_IO_SLOT_Y2);
    CHECK(plc_io_map_validate(&map, &diag) == PLC_OK);
}

static void test_pwm_only_on_its_rm_io(void)
{
    PlcIoMap map;
    PlcDiagnostic diag;
    int pwm1 = plc_io_function_index_by_name("PWM0_CH1");
    int pwm2 = plc_io_function_index_by_name("PWM0_CH2");
    int gpio = plc_io_function_index_by_name("GPIO");
    int rmio1 = plc_io_pin_index_by_name("RM_IO1");
    int other = plc_io_pin_index_by_name("GPIO0_B5");

    CHECK(pwm1 >= 0);
    CHECK(pwm2 >= 0);
    CHECK(gpio >= 0);
    CHECK(rmio1 >= 0);
    CHECK(other >= 0);

    plc_io_map_init(&map);
    /* PWM0_CH1 lives on RM_IO1 only. */
    CHECK(plc_io_map_set(&map, PLC_IO_SLOT_Y4, rmio1, pwm1, &diag) == PLC_OK);
    CHECK(map.slots[PLC_IO_SLOT_Y4].func == pwm1);
    CHECK(map.slots[PLC_IO_SLOT_Y4].kind == PLC_IO_KIND_RM_IO);

    /* RM_IO1 can also be plain GPIO — same pin, different function. */
    CHECK(plc_io_map_set(&map, PLC_IO_SLOT_Y4, rmio1, gpio, &diag) == PLC_OK);
    CHECK(map.slots[PLC_IO_SLOT_Y4].func == gpio);

    /* PWM on a pin whose RM_IO does not feed it must fail. */
    CHECK(plc_io_map_set(&map, PLC_IO_SLOT_Y3, other, pwm1, &diag) ==
          PLC_ERR_ARGUMENT);
}

static void test_legal_function_list(void)
{
    int list[16];
    int count;
    int rmio1 = plc_io_pin_index_by_name("RM_IO1");
    int plain = plc_io_pin_index_by_name("GPIO0_B5");

    /* Routed pin in a routable slot: every function its RM_IO can carry. */
    count = plc_io_legal_functions(PLC_IO_SLOT_Y2, rmio1, list, 16);
    CHECK(count == 2); /* GPIO + PWM0_CH1 */

    /* A routed pin that carries no PWM channel offers GPIO only. */
    CHECK(plain >= 0);
    count = plc_io_legal_functions(PLC_IO_SLOT_Y2, plain, list, 16);
    CHECK(count == 1);
    count = plc_io_legal_functions(PLC_IO_SLOT_X0, rmio1, list, 16);
    CHECK(count == 2); /* GPIO + PWM0_CH1, X0 can take it now */
}

static void test_json_roundtrip(void)
{
    PlcIoMap map;
    PlcIoMap restored;
    PlcDiagnostic diag;
    char buffer[PLC_IO_JSON_BUFFER_SIZE];
    int rmio1 = plc_io_pin_index_by_name("RM_IO1");
    int fixed = plc_io_pin_index_by_name("GPIO0_B5");
    int pwm1 = plc_io_function_index_by_name("PWM0_CH1");

    plc_io_map_init(&map);
    CHECK(plc_io_map_set(&map, PLC_IO_SLOT_X0, fixed, -1, &diag) == PLC_OK);
    CHECK(plc_io_map_set(&map, PLC_IO_SLOT_Y4, rmio1, pwm1, &diag) == PLC_OK);
    map.slots[PLC_IO_SLOT_X0].invert = 1u;
    map.slots[PLC_IO_SLOT_X0].hold = 1u;

    CHECK(plc_io_map_to_json(&map, buffer, sizeof(buffer), &diag) == PLC_OK);
    CHECK(strstr(buffer, "\"format\"") != NULL);
    CHECK(strstr(buffer, "GPIO0_B5") != NULL);
    CHECK(strstr(buffer, "PWM0_CH1") != NULL);

    CHECK(plc_io_map_from_json(&restored, buffer, &diag) == PLC_OK);
    CHECK(restored.slots[PLC_IO_SLOT_X0].pin == fixed);
    CHECK(restored.slots[PLC_IO_SLOT_X0].invert == 1u);
    CHECK(restored.slots[PLC_IO_SLOT_X0].hold == 1u);
    CHECK(restored.slots[PLC_IO_SLOT_Y4].pin == rmio1);
    CHECK(restored.slots[PLC_IO_SLOT_Y4].func == pwm1);
    CHECK(restored.slots[PLC_IO_SLOT_Y0].kind == PLC_IO_KIND_NONE);
}


static void test_json_rejects_bad_payload(void)
{
    PlcIoMap map;
    PlcDiagnostic diag;

    CHECK(plc_io_map_from_json(&map, "{}", &diag) == PLC_ERR_SYNTAX);
    CHECK(plc_io_map_from_json(&map, "not json", &diag) == PLC_ERR_SYNTAX);
    CHECK(plc_io_map_from_json(
              &map,
              "{\"format\":\"rk3506-plc-io\",\"version\":1,\"slots\":"
              "[{\"slot\":\"X0\",\"pin\":\"GPIO0_B5\",\"function\":\"PWM0_CH1\","
              "\"invert\":0}]}",
              &diag) == PLC_ERR_ARGUMENT);
    CHECK(plc_io_map_from_json(
              &map,
              "{\"format\":\"rk3506-plc-io\",\"version\":1,\"slots\":"
              "[{\"slot\":\"Q9\",\"pin\":\"GPIO0_A0\",\"function\":\"GPIO\","
              "\"invert\":0}]}",
              &diag) == PLC_ERR_SYNTAX);
}

static void test_empty_map_is_valid(void)
{
    PlcIoMap map;
    PlcDiagnostic diag;
    char buffer[PLC_IO_JSON_BUFFER_SIZE];

    plc_io_map_init(&map);
    CHECK(plc_io_map_validate(&map, &diag) == PLC_OK);
    CHECK(plc_io_map_to_json(&map, buffer, sizeof(buffer), &diag) == PLC_OK);

    /* An empty slot must not keep a stale pin after clear. */
    CHECK(plc_io_map_set(&map, PLC_IO_SLOT_Y2,
                         plc_io_pin_index_by_name("RM_IO1"), -1,
                         &diag) == PLC_OK);
    plc_io_map_clear(&map, PLC_IO_SLOT_Y2);
    CHECK(map.slots[PLC_IO_SLOT_Y2].pin == -1);
    CHECK(map.slots[PLC_IO_SLOT_Y2].func == -1);
    CHECK(plc_io_map_validate(&map, &diag) == PLC_OK);
}

int main(void)
{
    test_slot_geometry();
    test_all_slots_take_rm_io();
    test_duplicate_pin_rejected();
    test_pwm_only_on_its_rm_io();
    test_legal_function_list();
    test_json_roundtrip();
    test_json_rejects_bad_payload();
    test_empty_map_is_valid();

    if (g_failures != 0) {
        fprintf(stderr, "%d io map test(s) failed\n", g_failures);
        return 1;
    }
    printf("all io map tests passed\n");
    return 0;
}
