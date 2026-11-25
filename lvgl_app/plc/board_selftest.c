/* Board-side smoke test: exercises the real project files in /userdata/plc
 * through plc_store exactly as the app does, without any LVGL. */
#include "plc_store.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures;
static PlcStorePaths g_paths;

#define CHECK(expr)                                                          \
    do {                                                                     \
        if (!(expr)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); \
            ++g_failures;                                                    \
        }                                                                    \
    } while (0)

static void list_projects(void)
{
    char buffer[512];
    PlcDiagnostic diag;

    memset(&diag, 0, sizeof(diag));
    if (plc_store_list_projects(&g_paths, buffer, sizeof(buffer), &diag) !=
        PLC_OK) {
        fprintf(stderr, "list failed: %s\n", diag.message);
        return;
    }
    fprintf(stderr, "projects: [%s]\n", buffer);
}

int main(int argc, char **argv)
{
    PlcProject project;
    PlcDiagnostic diag;
    const char *target = (argc > 1) ? argv[1] : "demo";

    plc_store_paths_init(&g_paths, getenv("PLC_PROJECT_DIR"));
    fprintf(stderr, "dir: %s\n", g_paths.project_dir);
    list_projects();

    /* Optional single-project mode: just load argv[1] and report, so a
     * specific file (for example a legacy backup) can be probed on the board. */
    if (argc > 1) {
        memset(&project, 0, sizeof(project));
        memset(&diag, 0, sizeof(diag));
        {
            PlcStatus status = plc_store_load_project(&g_paths, target,
                                                     &project, &diag);

            fprintf(stderr, "LOAD %s: status=%d %s version=%u name=%s\n",
                    target, (int)status, diag.message,
                    (unsigned)project.version, project.name);
            return status == PLC_OK ? 0 : 1;
        }
    }

    /* 1. The board's own demo.json must load. If it is not there yet, create
     * one first so the test is self-contained on a fresh device. */
    memset(&project, 0, sizeof(project));
    memset(&diag, 0, sizeof(diag));
    {
        PlcStatus status = plc_store_load_project(&g_paths, "demo", &project,
                                                 &diag);

        if (status != PLC_OK) {
            plc_project_init(&project);
            (void)snprintf(project.name, sizeof(project.name), "demo");
            project.rungs[0].branches[0].contacts[0].type = PLC_CONTACT_NO;
            project.rungs[0].branches[0].contacts[0].device = PLC_DEV_X;
            project.rungs[0].branches[0].contacts[0].address = 0;
            project.rungs[0].coil = PLC_COIL_SET;
            project.rungs[0].coil_device = PLC_DEV_Y;
            project.rungs[0].coil_address = 0;
            memset(&diag, 0, sizeof(diag));
            CHECK(plc_store_save_project(&g_paths, "demo", &project, &diag) ==
                  PLC_OK);
        }
    }
    list_projects();

    memset(&project, 0, sizeof(project));
    memset(&diag, 0, sizeof(diag));
    {
        PlcStatus status = plc_store_load_project(&g_paths, "demo", &project,
                                                 &diag);

        fprintf(stderr, "LOAD demo: status=%d %s version=%u name=%s\n",
                (int)status, diag.message, (unsigned)project.version,
                project.name);
        CHECK(status == PLC_OK);
        CHECK(project.version == PLC_PROJECT_VERSION);
    }

    /* 2. Re-save it: the file must be rewritten as version 2 and load again. */
    memset(&diag, 0, sizeof(diag));
    CHECK(plc_store_save_project(&g_paths, "demo", &project, &diag) == PLC_OK);
    memset(&diag, 0, sizeof(diag));
    {
        PlcProject again;

        memset(&again, 0, sizeof(again));
        {
            PlcStatus status = plc_store_load_project(&g_paths, "demo", &again,
                                                      &diag);

            fprintf(stderr, "RELOAD demo: status=%d %s\n", (int)status,
                    diag.message);
            CHECK(status == PLC_OK);
        }
        /* Round-trip: saving twice produces the same bytes. */
        {
            char first[PLC_PROJECT_JSON_BUFFER_SIZE];
            char second[PLC_PROJECT_JSON_BUFFER_SIZE];

            memset(&diag, 0, sizeof(diag));
            CHECK(plc_project_to_json(&project, first, sizeof(first), &diag) ==
                  PLC_OK);
            memset(&diag, 0, sizeof(diag));
            CHECK(plc_project_to_json(&again, second, sizeof(second), &diag) ==
                  PLC_OK);
            CHECK(strcmp(first, second) == 0);
        }
    }

    /* 3. A new project under a fresh name must be created and loaded back. */
    {
        PlcProject fresh;

        plc_project_init(&fresh);
        (void)snprintf(fresh.name, sizeof(fresh.name), "board_selftest");
        fresh.scan_ms = 20u;
        fresh.rungs[0].branches[0].contacts[0].type = PLC_CONTACT_NO;
        fresh.rungs[0].branches[0].contacts[0].device = PLC_DEV_X;
        fresh.rungs[0].branches[0].contacts[0].address = 0;
        fresh.rungs[0].coil = PLC_COIL_SET;
        fresh.rungs[0].coil_device = PLC_DEV_Y;
        fresh.rungs[0].coil_address = 0;

        memset(&diag, 0, sizeof(diag));
        CHECK(plc_store_save_project(&g_paths, "board_selftest", &fresh,
                                     &diag) == PLC_OK);
        memset(&diag, 0, sizeof(diag));
        {
            PlcProject back;
            PlcStatus status;

            memset(&back, 0, sizeof(back));
            status = plc_store_load_project(&g_paths, "board_selftest", &back,
                                            &diag);
            fprintf(stderr, "LOAD board_selftest: status=%d %s\n", (int)status,
                    diag.message);
            CHECK(status == PLC_OK);
            CHECK(strcmp(back.name, "board_selftest") == 0);
        }

        memset(&diag, 0, sizeof(diag));
        CHECK(plc_store_delete_project(&g_paths, "board_selftest", &diag) ==
              PLC_OK);
    }

    list_projects();

    if (g_failures != 0) {
        fprintf(stderr, "%d board check(s) failed\n", g_failures);
        return 1;
    }
    printf("board self-test passed\n");
    return 0;
}
