#include "plc_program.h"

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

static void set_chain(PlcRung *rung, size_t column, PlcContactType type,
                      PlcDevice device, uint16_t address)
{
    PlcSlot *slot = &rung->chain[column];

    slot->kind = PLC_SLOT_CONTACT;
    slot->type = (uint8_t)type;
    slot->device = (uint8_t)device;
    slot->address = address;
}

static void set_branch(PlcRung *rung, uint8_t block, size_t branch,
                       size_t position, PlcContactType type, PlcDevice device,
                       uint16_t address)
{
    PlcSlot *slot = &rung->blocks[block].branches[branch][position];

    slot->kind = PLC_SLOT_CONTACT;
    slot->type = (uint8_t)type;
    slot->device = (uint8_t)device;
    slot->address = address;
}

/* Rung 0: X0 --(S) Y0
 * Rung 1: X1 --(R) Y0
 * Rung 2: X2 --( ) Y1
 * Rung 3: X3 NC --( ) Y2
 * Rung 4: (X0 + X1) --( ) Y3
 * Rung 5: X0 --(T) T0 1000 ms
 */
static void make_demo_project(PlcProject *project)
{
    PlcRung *rung;
    uint8_t block;

    plc_project_init(project);
    (void)snprintf(project->name, sizeof(project->name), "demo");
    project->scan_ms = 20u;

    rung = &project->rungs[0];
    set_chain(rung, 0, PLC_CONTACT_NO, PLC_DEV_X, 0);
    rung->coil = PLC_COIL_SET;
    rung->coil_device = PLC_DEV_Y;
    rung->coil_address = 0;

    rung = &project->rungs[1];
    set_chain(rung, 0, PLC_CONTACT_NO, PLC_DEV_X, 1);
    rung->coil = PLC_COIL_RST;
    rung->coil_device = PLC_DEV_Y;
    rung->coil_address = 0;

    rung = &project->rungs[2];
    set_chain(rung, 0, PLC_CONTACT_NO, PLC_DEV_X, 2);
    rung->coil = PLC_COIL_OUT;
    rung->coil_device = PLC_DEV_Y;
    rung->coil_address = 1;

    rung = &project->rungs[3];
    set_chain(rung, 0, PLC_CONTACT_NC, PLC_DEV_X, 3);
    rung->coil = PLC_COIL_OUT;
    rung->coil_device = PLC_DEV_Y;
    rung->coil_address = 2;

    rung = &project->rungs[4];
    block = plc_rung_add_block(rung, &rung->chain[0]);
    set_branch(rung, block, 0, 0, PLC_CONTACT_NO, PLC_DEV_X, 0);
    set_branch(rung, block, 1, 0, PLC_CONTACT_NO, PLC_DEV_X, 1);
    rung->coil = PLC_COIL_OUT;
    rung->coil_device = PLC_DEV_Y;
    rung->coil_address = 3;

    rung = &project->rungs[5];
    set_chain(rung, 0, PLC_CONTACT_NO, PLC_DEV_X, 0);
    rung->coil = PLC_COIL_TON;
    rung->coil_device = PLC_DEV_T;
    rung->coil_address = 0;
    rung->coil_time_ms = 1000u;
}

static void test_round_trip(void)
{
    PlcProject original;
    PlcProject loaded;
    char json[PLC_PROJECT_JSON_BUFFER_SIZE];
    PlcDiagnostic diag;

    make_demo_project(&original);

    memset(&diag, 0, sizeof(diag));
    CHECK(plc_project_to_json(&original, json, sizeof(json), &diag) == PLC_OK);

    memset(&loaded, 0, sizeof(loaded));
    memset(&diag, 0, sizeof(diag));
    CHECK(plc_project_from_json(&loaded, json, &diag) == PLC_OK);

    CHECK(strcmp(loaded.format, original.format) == 0);
    CHECK(loaded.version == original.version);
    CHECK(strcmp(loaded.dialect, original.dialect) == 0);
    CHECK(strcmp(loaded.name, original.name) == 0);
    CHECK(loaded.scan_ms == original.scan_ms);
    CHECK(plc_project_checksum(&loaded) == plc_project_checksum(&original));

    CHECK(loaded.rungs[0].coil == PLC_COIL_SET);
    CHECK(loaded.rungs[0].coil_device == PLC_DEV_Y);
    CHECK(loaded.rungs[0].chain[0].kind == PLC_SLOT_CONTACT);
    CHECK(loaded.rungs[0].chain[0].type == PLC_CONTACT_NO);
    CHECK(loaded.rungs[0].chain[0].address == 0);

    CHECK(loaded.rungs[3].chain[0].type == PLC_CONTACT_NC);

    /* The parallel block must survive with both branches. */
    CHECK(loaded.rungs[4].chain[0].kind == PLC_SLOT_BLOCK);
    {
        uint8_t block = loaded.rungs[4].chain[0].block;

        CHECK(plc_block_branch_count(&loaded.rungs[4], block, 0) == 1u);
        CHECK(plc_block_branch_count(&loaded.rungs[4], block, 1) == 1u);
        CHECK(loaded.rungs[4].blocks[block].branches[1][0].address == 1);
    }

    CHECK(loaded.rungs[5].coil == PLC_COIL_TON);
    CHECK(loaded.rungs[5].coil_device == PLC_DEV_T);
    CHECK(loaded.rungs[5].coil_time_ms == 1000u);
    CHECK(plc_rung_contact_count(&loaded.rungs[4]) == 2u);
}

static void test_checksum_mismatch(void)
{
    PlcProject project;
    PlcProject loaded;
    char json[PLC_PROJECT_JSON_BUFFER_SIZE];
    char *cursor;
    PlcDiagnostic diag;

    make_demo_project(&project);
    memset(&diag, 0, sizeof(diag));
    CHECK(plc_project_to_json(&project, json, sizeof(json), &diag) == PLC_OK);

    cursor = strstr(json, "\"scan_ms\":20");
    CHECK(cursor != NULL);
    if (cursor != NULL) {
        cursor[strlen("\"scan_ms\":20") - 1u] = '1';
    }

    memset(&loaded, 0, sizeof(loaded));
    memset(&diag, 0, sizeof(diag));
    CHECK(plc_project_from_json(&loaded, json, &diag) == PLC_ERR_LOGIC);
    CHECK(diag.status == PLC_ERR_LOGIC);
}

static void test_validation_errors(void)
{
    PlcProject project;
    PlcDiagnostic diag;

    /* X cannot be written by a coil. */
    make_demo_project(&project);
    project.rungs[0].coil_device = PLC_DEV_X;
    memset(&diag, 0, sizeof(diag));
    CHECK(plc_project_validate(&project, &diag) == PLC_ERR_ADDRESS);

    /* TON must use a T device. */
    make_demo_project(&project);
    project.rungs[5].coil_device = PLC_DEV_Y;
    memset(&diag, 0, sizeof(diag));
    CHECK(plc_project_validate(&project, &diag) == PLC_ERR_OPERAND);

    /* TON time must be non-zero. */
    make_demo_project(&project);
    project.rungs[5].coil_time_ms = 0u;
    memset(&diag, 0, sizeof(diag));
    CHECK(plc_project_validate(&project, &diag) == PLC_ERR_OPERAND);

    /* Non-TON coil cannot use T. */
    make_demo_project(&project);
    project.rungs[2].coil_device = PLC_DEV_T;
    memset(&diag, 0, sizeof(diag));
    CHECK(plc_project_validate(&project, &diag) == PLC_ERR_OPERAND);

    /* Out-of-range contact address, including one nested in a block. */
    make_demo_project(&project);
    project.rungs[2].chain[0].address = PLC_X_COUNT;
    memset(&diag, 0, sizeof(diag));
    CHECK(plc_project_validate(&project, &diag) == PLC_ERR_ADDRESS);

    make_demo_project(&project);
    {
        uint8_t block = project.rungs[4].chain[0].block;

        project.rungs[4].blocks[block].branches[1][0].address = PLC_X_COUNT;
    }
    memset(&diag, 0, sizeof(diag));
    CHECK(plc_project_validate(&project, &diag) == PLC_ERR_ADDRESS);

    /* Unsupported format. */
    make_demo_project(&project);
    (void)snprintf(project.format, sizeof(project.format), "other");
    memset(&diag, 0, sizeof(diag));
    CHECK(plc_project_validate(&project, &diag) == PLC_ERR_ARGUMENT);

    /* Unsupported version. */
    make_demo_project(&project);
    project.version = 99u;
    memset(&diag, 0, sizeof(diag));
    CHECK(plc_project_validate(&project, &diag) == PLC_ERR_ARGUMENT);
}

static void test_deserialize_errors(void)
{
    PlcProject project;
    PlcDiagnostic diag;

    memset(&diag, 0, sizeof(diag));
    CHECK(plc_project_from_json(&project, "not json", &diag) ==
          PLC_ERR_SYNTAX);

    memset(&diag, 0, sizeof(diag));
    CHECK(plc_project_from_json(&project, "[]", &diag) == PLC_ERR_OPERAND);

    /* Missing checksum field is rejected for every version. */
    memset(&diag, 0, sizeof(diag));
    CHECK(plc_project_from_json(
              &project,
              "{\"format\":\"rk3506-plc\",\"version\":4,\"scan_ms\":20}",
              &diag) == PLC_ERR_LOGIC);

    memset(&diag, 0, sizeof(diag));
    CHECK(plc_project_from_json(
              &project,
              "{\"format\":\"rk3506-plc\",\"version\":1,\"scan_ms\":20}",
              &diag) == PLC_ERR_LOGIC);
}

static void test_empty_project(void)
{
    PlcProject project;
    PlcProject loaded;
    char json[PLC_PROJECT_JSON_BUFFER_SIZE];
    PlcDiagnostic diag;

    plc_project_init(&project);
    memset(&diag, 0, sizeof(diag));
    CHECK(plc_project_to_json(&project, json, sizeof(json), &diag) == PLC_OK);

    memset(&loaded, 0, sizeof(loaded));
    memset(&diag, 0, sizeof(diag));
    CHECK(plc_project_from_json(&loaded, json, &diag) == PLC_OK);
    CHECK(loaded.scan_ms == 20u);
    for (size_t i = 0; i < PLC_MODEL_RUNGS; ++i) {
        CHECK(loaded.rungs[i].coil == PLC_COIL_NONE);
        CHECK(plc_rung_contact_count(&loaded.rungs[i]) == 0u);
    }
}

/* A deep tree must survive a save/load cycle unchanged. */
static void test_deep_tree_round_trip(void)
{
    PlcProject project;
    PlcProject loaded;
    char json[PLC_PROJECT_JSON_BUFFER_SIZE];
    char again[PLC_PROJECT_JSON_BUFFER_SIZE];
    PlcDiagnostic diag;
    PlcRung *rung;
    uint8_t outer;
    uint8_t inner;

    make_demo_project(&project);
    rung = &project.rungs[6];
    set_chain(rung, 0, PLC_CONTACT_NO, PLC_DEV_X, 0);
    outer = plc_rung_add_block(rung, &rung->chain[1]);
    set_branch(rung, outer, 0, 0, PLC_CONTACT_NO, PLC_DEV_X, 1);
    inner = plc_rung_add_block(rung, &rung->blocks[outer].branches[1][0]);
    set_branch(rung, inner, 0, 0, PLC_CONTACT_NO, PLC_DEV_X, 2);
    set_branch(rung, inner, 1, 0, PLC_CONTACT_NO, PLC_DEV_X, 3);
    set_branch(rung, inner, 0, 1, PLC_CONTACT_NC, PLC_DEV_X, 0);
    rung->coil = PLC_COIL_OUT;
    rung->coil_device = PLC_DEV_Y;
    rung->coil_address = 4;

    memset(&diag, 0, sizeof(diag));
    CHECK(plc_project_to_json(&project, json, sizeof(json), &diag) == PLC_OK);

    memset(&loaded, 0, sizeof(loaded));
    memset(&diag, 0, sizeof(diag));
    CHECK(plc_project_from_json(&loaded, json, &diag) == PLC_OK);
    CHECK(plc_rung_contact_count(&loaded.rungs[6]) == 5u);
    CHECK(plc_project_checksum(&loaded) == plc_project_checksum(&project));

    memset(&diag, 0, sizeof(diag));
    CHECK(plc_project_to_json(&loaded, again, sizeof(again), &diag) == PLC_OK);
    CHECK(strcmp(json, again) == 0);
}

int main(void)
{
    test_round_trip();
    test_checksum_mismatch();
    test_validation_errors();
    test_deserialize_errors();
    test_empty_project();
    test_deep_tree_round_trip();

    if (g_failures != 0) {
        fprintf(stderr, "%d project test(s) failed\n", g_failures);
        return 1;
    }
    printf("all project tests passed\n");
    return 0;
}
