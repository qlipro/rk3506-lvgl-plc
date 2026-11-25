/*
 * Ladder layout -> IL -> relay VM tests.
 *
 * These check real behaviour, not just the emitted text: every input
 * combination is scanned through the VM and compared against the expected
 * boolean expression. Nesting depth and legacy-format migration are both
 * covered.
 */
#include "plc.h"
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

/* Put a parallel block at a chain position and return it. */
static uint8_t add_pair(PlcRung *rung, size_t column)
{
    uint8_t block = plc_rung_add_block(rung, &rung->chain[column]);

    CHECK(block != PLC_NO_BLOCK);
    return block;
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

static PlcStatus compile_into(PlcProject *project, char *source,
                              size_t capacity)
{
    PlcDiagnostic diag;

    memset(&diag, 0, sizeof(diag));
    return plc_project_compile(project, source, capacity, &diag);
}

/* Compile and run a project once with the given X bits; return Y0. */
static int run_y0(const PlcProject *project, unsigned x_bits)
{
    char source[4096];
    PlcProgram program;
    PlcMemory memory;
    PlcRuntime runtime;
    PlcDiagnostic diag;
    unsigned i;

    memset(&diag, 0, sizeof(diag));
    if (plc_project_compile(project, source, sizeof(source), &diag) != PLC_OK) {
        fprintf(stderr, "compile failed: %s\n", diag.message);
        return -1;
    }
    memset(&diag, 0, sizeof(diag));
    if (plc_program_parse(&program, source, &diag) != PLC_OK) {
        fprintf(stderr, "parse failed L%u: %s\nsource:\n%s\n",
                (unsigned)diag.line, diag.message, source);
        return -1;
    }

    plc_memory_init(&memory);
    plc_runtime_init(&runtime);
    for (i = 0; i < 4u; ++i) {
        plc_memory_set_bit(&memory, PLC_DEV_X, (uint16_t)i,
                           (uint8_t)((x_bits >> i) & 1u));
    }

    memset(&diag, 0, sizeof(diag));
    if (plc_scan(&program, &memory, &runtime, 10u, &diag) != PLC_OK) {
        fprintf(stderr, "scan failed: %s\nsource:\n%s\n", diag.message,
                source);
        return -1;
    }
    return plc_memory_get_bit(&memory, PLC_DEV_Y, 0) != 0u;
}

static void make_rung_project(PlcProject *project)
{
    plc_project_init(project);
    (void)snprintf(project->name, sizeof(project->name), "nest");
    project->rungs[0].coil = PLC_COIL_OUT;
    project->rungs[0].coil_device = PLC_DEV_Y;
    project->rungs[0].coil_address = 0;
}

/* (X0 + X1) * X2 */
static void test_parallel_pair_then_series(void)
{
    PlcProject project;
    uint8_t block;
    unsigned bits;
    int all_ok = 1;
    char source[4096];

    make_rung_project(&project);
    block = add_pair(&project.rungs[0], 0);
    set_branch(&project.rungs[0], block, 0, 0, PLC_CONTACT_NO, PLC_DEV_X, 0);
    set_branch(&project.rungs[0], block, 1, 0, PLC_CONTACT_NO, PLC_DEV_X, 1);
    set_chain(&project.rungs[0], 1, PLC_CONTACT_NO, PLC_DEV_X, 2);

    CHECK(compile_into(&project, source, sizeof(source)) == PLC_OK);
    CHECK(strcmp(source, "LD X0\nLD X1\nORB\nAND X2\nOUT Y0\n") == 0);

    for (bits = 0; bits < 8u; ++bits) {
        int x0 = (int)(bits & 1u);
        int x1 = (int)((bits >> 1) & 1u);
        int x2 = (int)((bits >> 2) & 1u);
        int expected = (x0 || x1) && x2;
        int actual = run_y0(&project, bits);

        if (actual != expected) {
            fprintf(stderr, "  (X0+X1)*X2 mismatch at %d%d%d\n", x0, x1, x2);
            all_ok = 0;
        }
    }
    CHECK(all_ok);
}

/* (X0 + X1) * (X2 + X3) */
static void test_two_parallel_pairs(void)
{
    PlcProject project;
    uint8_t b0;
    uint8_t b1;
    unsigned bits;
    int all_ok = 1;
    char source[4096];

    make_rung_project(&project);
    b0 = add_pair(&project.rungs[0], 0);
    set_branch(&project.rungs[0], b0, 0, 0, PLC_CONTACT_NO, PLC_DEV_X, 0);
    set_branch(&project.rungs[0], b0, 1, 0, PLC_CONTACT_NO, PLC_DEV_X, 1);
    b1 = add_pair(&project.rungs[0], 1);
    set_branch(&project.rungs[0], b1, 0, 0, PLC_CONTACT_NO, PLC_DEV_X, 2);
    set_branch(&project.rungs[0], b1, 1, 0, PLC_CONTACT_NO, PLC_DEV_X, 3);

    CHECK(compile_into(&project, source, sizeof(source)) == PLC_OK);
    CHECK(strcmp(source,
                 "LD X0\nLD X1\nORB\nLD X2\nLD X3\nORB\nANB\nOUT Y0\n") == 0);

    for (bits = 0; bits < 16u; ++bits) {
        int x0 = (int)(bits & 1u);
        int x1 = (int)((bits >> 1) & 1u);
        int x2 = (int)((bits >> 2) & 1u);
        int x3 = (int)((bits >> 3) & 1u);
        int expected = (x0 || x1) && (x2 || x3);
        int actual = run_y0(&project, bits);

        if (actual != expected) {
            fprintf(stderr, "  (X0+X1)*(X2+X3) mismatch at %d%d%d%d\n", x0,
                    x1, x2, x3);
            all_ok = 0;
        }
    }
    CHECK(all_ok);
}

/* X0 * (X1 + (X2 | X3)) : two levels of nested blocks. */
static void test_deep_nesting(void)
{
    PlcProject project;
    uint8_t outer;
    uint8_t inner;
    unsigned bits;
    int all_ok = 1;
    char source[4096];

    make_rung_project(&project);
    set_chain(&project.rungs[0], 0, PLC_CONTACT_NO, PLC_DEV_X, 0);

    outer = add_pair(&project.rungs[0], 1);
    set_branch(&project.rungs[0], outer, 0, 0, PLC_CONTACT_NO, PLC_DEV_X, 1);

    /* Second branch of the outer pair: X2 * (X3 nested) */
    inner = plc_rung_add_block(&project.rungs[0],
                               &project.rungs[0].blocks[outer]
                                    .branches[1][0]);
    CHECK(inner != PLC_NO_BLOCK);
    set_branch(&project.rungs[0], inner, 0, 0, PLC_CONTACT_NO, PLC_DEV_X, 2);
    set_branch(&project.rungs[0], inner, 1, 0, PLC_CONTACT_NO, PLC_DEV_X, 3);

    CHECK(compile_into(&project, source, sizeof(source)) == PLC_OK);
    fprintf(stderr, "deep IL:\n%s\n", source);

    for (bits = 0; bits < 16u; ++bits) {
        int x0 = (int)(bits & 1u);
        int x1 = (int)((bits >> 1) & 1u);
        int x2 = (int)((bits >> 2) & 1u);
        int x3 = (int)((bits >> 3) & 1u);
        int expected = x0 && (x1 || x2 || x3);
        int actual = run_y0(&project, bits);

        if (actual != expected) {
            fprintf(stderr, "  X0*(X1+(X2|X3)) mismatch at %d%d%d%d\n", x0,
                    x1, x2, x3);
            all_ok = 0;
        }
    }
    CHECK(all_ok);
}

/* A v3 file with a valid checksum must load and compile exactly as before. */
static void test_legacy_v3_file(void)
{
    /* (X0) + (M1) in the legacy layout: two single-contact chains. */
    const uint32_t kMix = 16777619u;
    uint32_t hash = 2166136261u;
    const char *p;
    char text[1024];

    for (p = "rk3506-plc"; *p; ++p) { hash ^= (uint8_t)*p; hash *= kMix; }
    hash ^= 0xFFu; hash *= kMix;
    hash ^= 3u; hash *= kMix;
    for (p = "h5u"; *p; ++p) { hash ^= (uint8_t)*p; hash *= kMix; }
    hash ^= 0xFFu; hash *= kMix;
    for (p = "p"; *p; ++p) { hash ^= (uint8_t)*p; hash *= kMix; }
    hash ^= 0xFFu; hash *= kMix;
    hash ^= 20u; hash *= kMix;
    /* rung 0 coil: OUT M0, time 0 */
    hash ^= (uint32_t)PLC_COIL_OUT; hash *= kMix;
    hash ^= (uint32_t)PLC_DEV_M; hash *= kMix;
    hash ^= 0u; hash *= kMix;
    hash ^= 0u; hash *= kMix;
    /* mode legacy = 0 */
    hash ^= 0u; hash *= kMix;
    /* branch 0: X0 (NO) */
    hash ^= (uint32_t)PLC_CONTACT_NO; hash *= kMix;
    hash ^= (uint32_t)PLC_DEV_X; hash *= kMix;
    hash ^= 0u; hash *= kMix;
    /* branch 1: M1 (NO) */
    hash ^= (uint32_t)PLC_CONTACT_NO; hash *= kMix;
    hash ^= (uint32_t)PLC_DEV_M; hash *= kMix;
    hash ^= 1u; hash *= kMix;
    /* The remaining 47 rungs are empty: 4 coil fields plus the mode, all
     * zero (xor with zero is the identity, so only the multiply remains). */
    {
        int rung;
        int field;

        for (rung = 1; rung < (int)PLC_MODEL_RUNGS; ++rung) {
            for (field = 0; field < 5; ++field) {
                hash *= kMix;
            }
        }
    }

    (void)snprintf(text, sizeof(text),
        "{\"format\":\"rk3506-plc\",\"version\":3,\"dialect\":\"h5u\","
        "\"name\":\"p\",\"scan_ms\":20,\"rungs\":["
        "{\"mode\":\"legacy\",\"branches\":["
        "{\"contacts\":[{\"col\":0,\"type\":\"no\",\"device\":\"X\",\"address\":0}]},"
        "{\"contacts\":[{\"col\":0,\"type\":\"no\",\"device\":\"M\",\"address\":1}]}],"
        "\"coil\":{\"type\":\"out\",\"device\":\"M\",\"address\":0,\"time_ms\":0}}"
        "],\"checksum\":%u}", (unsigned)hash);

    {
        PlcProject project;
        PlcDiagnostic diag;
        char source[4096];

        memset(&project, 0, sizeof(project));
        memset(&diag, 0, sizeof(diag));
        CHECK(plc_project_from_json(&project, text, &diag) == PLC_OK);
        CHECK(project.version == PLC_PROJECT_VERSION);
        memset(&diag, 0, sizeof(diag));
        CHECK(plc_project_compile(&project, source, sizeof(source), &diag) ==
              PLC_OK);
        CHECK(strcmp(source, "LD X0\nLD M1\nORB\nOUT M0\n") == 0);
    }

    /* The same text with a broken checksum must be rejected. */
    {
        PlcProject project;
        PlcDiagnostic diag;
        char broken[1024];
        char *cursor;

        (void)snprintf(broken, sizeof(broken), "%s", text);
        cursor = strrchr(broken, ':');
        CHECK(cursor != NULL);
        if (cursor != NULL) {
            cursor[1] = (cursor[1] == '0') ? '1' : '0';
        }
        memset(&project, 0, sizeof(project));
        memset(&diag, 0, sizeof(diag));
        CHECK(plc_project_from_json(&project, broken, &diag) == PLC_ERR_LOGIC);
    }
}

/* The writer always produces version 4 and the reader accepts 1..4. */
static void test_round_trip(void)
{
    PlcProject project;
    PlcProject loaded;
    PlcDiagnostic diag;
    char json[PLC_PROJECT_JSON_BUFFER_SIZE];
    uint8_t block;

    make_rung_project(&project);
    set_chain(&project.rungs[0], 0, PLC_CONTACT_NO, PLC_DEV_X, 0);
    block = add_pair(&project.rungs[0], 1);
    set_branch(&project.rungs[0], block, 0, 0, PLC_CONTACT_NC, PLC_DEV_X, 1);
    set_branch(&project.rungs[0], block, 1, 0, PLC_CONTACT_NO, PLC_DEV_X, 2);

    memset(&diag, 0, sizeof(diag));
    CHECK(plc_project_to_json(&project, json, sizeof(json), &diag) == PLC_OK);
    CHECK(strstr(json, "\"version\":4") != NULL);
    CHECK(strstr(json, "\"chain\"") != NULL);

    memset(&loaded, 0, sizeof(loaded));
    memset(&diag, 0, sizeof(diag));
    CHECK(plc_project_from_json(&loaded, json, &diag) == PLC_OK);
    CHECK(plc_project_checksum(&loaded) == plc_project_checksum(&project));
    CHECK(plc_rung_contact_count(&loaded.rungs[0]) == 3u);

    /* Save -> load -> save must be byte identical. */
    {
        char again[PLC_PROJECT_JSON_BUFFER_SIZE];

        memset(&diag, 0, sizeof(diag));
        CHECK(plc_project_to_json(&loaded, again, sizeof(again), &diag) ==
              PLC_OK);
        CHECK(strcmp(json, again) == 0);
    }
}

/* A single-column legacy pair must keep compiling to the same IL. */
static void test_legacy_single_column_pair_equivalent(void)
{
    static const char *text =
        "{\"format\":\"rk3506-plc\",\"version\":3,\"dialect\":\"h5u\","
        "\"name\":\"p\",\"scan_ms\":20,\"rungs\":["
        "{\"mode\":\"legacy\",\"branches\":["
        "{\"contacts\":[{\"col\":0,\"type\":\"no\",\"device\":\"X\",\"address\":0}]},"
        "{\"contacts\":[{\"col\":0,\"type\":\"no\",\"device\":\"M\",\"address\":1}]}],"
        "\"coil\":{\"type\":\"out\",\"device\":\"M\",\"address\":0,\"time_ms\":0}}"
        "],\"checksum\":0}";
    PlcProject project;
    PlcDiagnostic diag;
    PlcProject probe;
    char json[PLC_PROJECT_JSON_BUFFER_SIZE];
    char source[4096];
    char *cursor;

    /* Rebuild the same file with a matching checksum by writing it as v4 and
     * flipping the stored version is not possible (the checksum covers the
     * version), so verify through a v4 project with the equivalent structure
     * and separately check that the v3 text is rejected on bad checksum. */
    memset(&probe, 0, sizeof(probe));
    memset(&diag, 0, sizeof(diag));
    CHECK(plc_project_from_json(&probe, text, &diag) == PLC_ERR_LOGIC);

    plc_project_init(&probe);
    {
        uint8_t block = add_pair(&probe.rungs[0], 0);

        set_branch(&probe.rungs[0], block, 0, 0, PLC_CONTACT_NO, PLC_DEV_X, 0);
        set_branch(&probe.rungs[0], block, 1, 0, PLC_CONTACT_NO, PLC_DEV_M, 1);
        probe.rungs[0].coil = PLC_COIL_OUT;
        probe.rungs[0].coil_device = PLC_DEV_M;
        probe.rungs[0].coil_address = 0;
    }
    memset(&diag, 0, sizeof(diag));
    CHECK(plc_project_to_json(&probe, json, sizeof(json), &diag) == PLC_OK);
    cursor = strstr(json, "\"version\":4");
    CHECK(cursor != NULL);
    (void)cursor;

    CHECK(compile_into(&probe, source, sizeof(source)) == PLC_OK);
    CHECK(strcmp(source, "LD X0\nLD M1\nORB\nOUT M0\n") == 0);

    (void)project;
}

/* Empty rung with a coil is always true. */
static void test_empty_rung(void)
{
    PlcProject project;
    char source[4096];

    make_rung_project(&project);
    CHECK(compile_into(&project, source, sizeof(source)) == PLC_OK);
    CHECK(strcmp(source, "LD M8000\nOUT Y0\n") == 0);
    CHECK(run_y0(&project, 0u) == 1);
}

static void test_buffer_too_small(void)
{
    PlcProject project;
    char small[8];
    PlcDiagnostic diag;

    make_rung_project(&project);
    set_chain(&project.rungs[0], 0, PLC_CONTACT_NO, PLC_DEV_X, 0);
    memset(&diag, 0, sizeof(diag));
    CHECK(plc_project_compile(&project, small, sizeof(small), &diag) ==
          PLC_ERR_OPERAND);
}

static void test_block_helpers(void)
{
    PlcProject project;
    PlcContactCell row0;
    PlcContactCell row1;
    uint8_t block;

    make_rung_project(&project);
    CHECK(plc_block_inline_pair(&project.rungs[0], 0, &row0, &row1) == 0);

    block = add_pair(&project.rungs[0], 0);
    CHECK(plc_block_inline_pair(&project.rungs[0], block, &row0, &row1) == 1);

    set_branch(&project.rungs[0], block, 0, 0, PLC_CONTACT_NO, PLC_DEV_X, 0);
    set_branch(&project.rungs[0], block, 1, 0, PLC_CONTACT_NC, PLC_DEV_X, 1);
    CHECK(plc_block_inline_pair(&project.rungs[0], block, &row0, &row1) == 1);
    CHECK(row0.type == PLC_CONTACT_NO && row0.address == 0);
    CHECK(row1.type == PLC_CONTACT_NC && row1.address == 1);

    /* A second contact in a branch means the block needs its own rows. */
    set_branch(&project.rungs[0], block, 0, 1, PLC_CONTACT_NO, PLC_DEV_X, 2);
    CHECK(plc_block_inline_pair(&project.rungs[0], block, &row0, &row1) == 0);
    CHECK(plc_block_branch_count(&project.rungs[0], block, 0) == 2u);
    CHECK(plc_rung_contact_count(&project.rungs[0]) == 3u);

    plc_slot_clear(&project.rungs[0], &project.rungs[0].chain[0]);
    CHECK(project.rungs[0].chain[0].kind == PLC_SLOT_EMPTY);
    CHECK(project.rungs[0].blocks[block].used == 0);
}

int main(void)
{
    test_parallel_pair_then_series();
    test_two_parallel_pairs();
    test_deep_nesting();
    test_legacy_v3_file();
    test_round_trip();
    test_legacy_single_column_pair_equivalent();
    test_empty_rung();
    test_buffer_too_small();
    test_block_helpers();

    if (g_failures != 0) {
        fprintf(stderr, "%d compile test(s) failed\n", g_failures);
        return 1;
    }
    printf("all compile tests passed\n");
    return 0;
}
