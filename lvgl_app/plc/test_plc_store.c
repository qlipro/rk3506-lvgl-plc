#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "plc_store.h"

#include <stdio.h>
#include <stdlib.h>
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

static char *read_all(const char *path, size_t *size_out)
{
    FILE *file;
    long size;
    char *buffer;

    file = fopen(path, "rb");
    if (file == NULL) {
        return NULL;
    }
    if (fseek(file, 0L, SEEK_END) != 0) {
        fclose(file);
        return NULL;
    }
    size = ftell(file);
    if (size < 0L) {
        fclose(file);
        return NULL;
    }
    if (fseek(file, 0L, SEEK_SET) != 0) {
        fclose(file);
        return NULL;
    }
    buffer = (char *)malloc((size_t)size + 1u);
    if (buffer == NULL) {
        fclose(file);
        return NULL;
    }
    if (size > 0L && fread(buffer, 1u, (size_t)size, file) != (size_t)size) {
        free(buffer);
        fclose(file);
        return NULL;
    }
    buffer[size] = '\0';
    fclose(file);
    if (size_out != NULL) {
        *size_out = (size_t)size;
    }
    return buffer;
}

static void make_project(PlcProject *project, const char *name,
                         uint32_t scan_ms)
{
    plc_project_init(project);
    (void)snprintf(project->name, sizeof(project->name), "%s", name);
    project->scan_ms = scan_ms;

    project->rungs[0].chain[0].kind = PLC_SLOT_CONTACT;
    project->rungs[0].chain[0].type = PLC_CONTACT_NO;
    project->rungs[0].chain[0].device = PLC_DEV_X;
    project->rungs[0].chain[0].address = 0;
    project->rungs[0].coil = PLC_COIL_OUT;
    project->rungs[0].coil_device = PLC_DEV_Y;
    project->rungs[0].coil_address = 0;
}

static void test_save_load_round_trip(PlcStorePaths *paths, const char *dir)
{
    PlcProject project;
    PlcProject loaded;
    PlcDiagnostic diag;
    char final_path[256];
    char tmp_path[256];

    make_project(&project, "demo", 20u);

    memset(&diag, 0, sizeof(diag));
    CHECK(plc_store_save_project(paths, "demo", &project, &diag) == PLC_OK);

    (void)snprintf(final_path, sizeof(final_path), "%s/demo.json",
                   paths->project_dir);
    (void)snprintf(tmp_path, sizeof(tmp_path), "%s/demo.json.tmp",
                   paths->project_dir);

    /* The target exists and no temporary file is left behind. */
    {
        FILE *probe = fopen(final_path, "rb");
        CHECK(probe != NULL);
        if (probe != NULL) {
            fclose(probe);
        }
    }
    CHECK(access(tmp_path, F_OK) != 0);

    memset(&loaded, 0, sizeof(loaded));
    memset(&diag, 0, sizeof(diag));
    CHECK(plc_store_load_project(paths, "demo", &loaded, &diag) == PLC_OK);
    CHECK(strcmp(loaded.name, "demo") == 0);
    CHECK(loaded.scan_ms == 20u);
    CHECK(loaded.rungs[0].coil == PLC_COIL_OUT);
    CHECK(loaded.rungs[0].coil_address == 0);

    (void)dir;
}

static void test_backup_on_overwrite(PlcStorePaths *paths)
{
    PlcProject first;
    PlcProject second;
    PlcProject loaded_backup;
    PlcDiagnostic diag;
    char backup_path[256];
    char *backup_text;
    size_t backup_size = 0u;

    make_project(&first, "demo", 20u);
    memset(&diag, 0, sizeof(diag));
    CHECK(plc_store_save_project(paths, "demo", &first, &diag) == PLC_OK);

    make_project(&second, "demo", 50u);
    memset(&diag, 0, sizeof(diag));
    CHECK(plc_store_save_project(paths, "demo", &second, &diag) == PLC_OK);

    (void)snprintf(backup_path, sizeof(backup_path), "%s/demo.json.bak",
                   paths->project_dir);
    backup_text = read_all(backup_path, &backup_size);
    CHECK(backup_text != NULL);
    CHECK(backup_size > 0u);

    if (backup_text != NULL) {
        memset(&loaded_backup, 0, sizeof(loaded_backup));
        memset(&diag, 0, sizeof(diag));
        CHECK(plc_project_from_json(&loaded_backup, backup_text, &diag) ==
              PLC_OK);
        CHECK(loaded_backup.scan_ms == 20u);
        CHECK(plc_project_checksum(&loaded_backup) ==
              plc_project_checksum(&first));
        free(backup_text);
    }

    /* The live file now holds the second version. */
    {
        PlcProject loaded;
        memset(&loaded, 0, sizeof(loaded));
        memset(&diag, 0, sizeof(diag));
        CHECK(plc_store_load_project(paths, "demo", &loaded, &diag) == PLC_OK);
        CHECK(loaded.scan_ms == 50u);
    }
}

static void test_list_and_delete(PlcStorePaths *paths)
{
    PlcProject project;
    PlcDiagnostic diag;
    char list[256];

    make_project(&project, "alpha", 20u);
    memset(&diag, 0, sizeof(diag));
    CHECK(plc_store_save_project(paths, "alpha", &project, &diag) == PLC_OK);

    make_project(&project, "beta", 20u);
    memset(&diag, 0, sizeof(diag));
    CHECK(plc_store_save_project(paths, "beta", &project, &diag) == PLC_OK);

    memset(&diag, 0, sizeof(diag));
    CHECK(plc_store_list_projects(paths, list, sizeof(list), &diag) == PLC_OK);
    fprintf(stderr, "list: [%s]\n", list);
    CHECK(strstr(list, "alpha") != NULL);
    CHECK(strstr(list, "beta") != NULL);

    memset(&diag, 0, sizeof(diag));
    CHECK(plc_store_delete_project(paths, "alpha", &diag) == PLC_OK);

    memset(&diag, 0, sizeof(diag));
    CHECK(plc_store_load_project(paths, "alpha", &project, &diag) != PLC_OK);

    memset(&diag, 0, sizeof(diag));
    CHECK(plc_store_list_projects(paths, list, sizeof(list), &diag) == PLC_OK);
    CHECK(strstr(list, "alpha") == NULL);
    CHECK(strstr(list, "beta") != NULL);
}

static void test_list_names_load_each(void)
{
    char template[] = "/tmp/plc_names_XXXXXX";
    char *dir = mkdtemp(template);
    PlcStorePaths paths;
    PlcProject project;
    PlcDiagnostic diag;
    char list[256];
    const char *cursor;
    int seen = 0;

    CHECK(dir != NULL);
    if (dir == NULL) {
        return;
    }
    plc_store_paths_init(&paths, dir);

    make_project(&project, "one", 20u);
    memset(&diag, 0, sizeof(diag));
    CHECK(plc_store_save_project(&paths, "one", &project, &diag) == PLC_OK);
    make_project(&project, "two", 20u);
    memset(&diag, 0, sizeof(diag));
    CHECK(plc_store_save_project(&paths, "two", &project, &diag) == PLC_OK);
    make_project(&project, "three", 20u);
    memset(&diag, 0, sizeof(diag));
    CHECK(plc_store_save_project(&paths, "three", &project, &diag) == PLC_OK);

    memset(&diag, 0, sizeof(diag));
    CHECK(plc_store_list_projects(&paths, list, sizeof(list), &diag) == PLC_OK);

    /* Split the newline-separated list and load each entry by its exact
     * length. A consumer that copies from the raw pointer would pull in the
     * rest of the list and fail to match any file. */
    cursor = list;
    while (*cursor != '\0') {
        const char *end = strchr(cursor, '\n');
        size_t length = end != NULL ? (size_t)(end - cursor) : strlen(cursor);
        char name[PLC_STORE_NAME_MAX + 1u];

        CHECK(length <= PLC_STORE_NAME_MAX);
        memcpy(name, cursor, length);
        name[length] = '\0';

        memset(&diag, 0, sizeof(diag));
        CHECK(plc_store_validate_name(name, &diag) == PLC_OK);

        memset(&project, 0, sizeof(project));
        memset(&diag, 0, sizeof(diag));
        CHECK(plc_store_load_project(&paths, name, &project, &diag) == PLC_OK);
        CHECK(strcmp(project.name, name) == 0);
        ++seen;

        if (end == NULL) {
            break;
        }
        cursor = end + 1;
    }
    CHECK(seen == 3);
}

static void test_name_validation(void)
{
    PlcDiagnostic diag;

    memset(&diag, 0, sizeof(diag));
    CHECK(plc_store_validate_name("demo", &diag) == PLC_OK);
    CHECK(plc_store_validate_name("my_proj-1", &diag) == PLC_OK);

    memset(&diag, 0, sizeof(diag));
    CHECK(plc_store_validate_name("", &diag) == PLC_ERR_ARGUMENT);

    memset(&diag, 0, sizeof(diag));
    CHECK(plc_store_validate_name("../escape", &diag) == PLC_ERR_ARGUMENT);

    memset(&diag, 0, sizeof(diag));
    CHECK(plc_store_validate_name("a/b", &diag) == PLC_ERR_ARGUMENT);

    memset(&diag, 0, sizeof(diag));
    CHECK(plc_store_validate_name("bad name", &diag) == PLC_ERR_ARGUMENT);

    {
        char long_name[40];
        memset(long_name, 'a', sizeof(long_name) - 1u);
        long_name[sizeof(long_name) - 1u] = '\0';
        memset(&diag, 0, sizeof(diag));
        CHECK(plc_store_validate_name(long_name, &diag) == PLC_ERR_ARGUMENT);
    }
}

static void test_check_space(PlcStorePaths *paths)
{
    PlcDiagnostic diag;

    memset(&diag, 0, sizeof(diag));
    CHECK(plc_store_check_space(paths->project_dir, 1024u, &diag) == PLC_OK);

    /* A path that does not exist cannot be queried. */
    memset(&diag, 0, sizeof(diag));
    CHECK(plc_store_check_space("/no/such/path/here", 1024u, &diag) ==
          PLC_ERR_ARGUMENT);
}

static void test_corrupt_file(PlcStorePaths *paths)
{
    PlcProject project;
    PlcDiagnostic diag;
    char path[256];
    char *text;
    size_t size = 0u;

    make_project(&project, "corrupt", 20u);
    memset(&diag, 0, sizeof(diag));
    CHECK(plc_store_save_project(paths, "corrupt", &project, &diag) == PLC_OK);

    (void)snprintf(path, sizeof(path), "%s/corrupt.json", paths->project_dir);
    text = read_all(path, &size);
    CHECK(text != NULL);
    if (text != NULL) {
        /* Change the last digit of the checksum value; the JSON stays valid
         * but the checksum no longer matches. */
        char *cursor = strstr(text, "\"checksum\":");

        if (cursor != NULL) {
            char *digit = cursor + 11;

            while (*digit >= '0' && *digit <= '9') {
                ++digit;
            }
            if (digit > cursor + 11) {
                *(digit - 1) = (*(digit - 1) == '0') ? '1' : '0';
            }
        }
        {
            FILE *file = fopen(path, "wb");
            CHECK(file != NULL);
            if (file != NULL) {
                (void)fwrite(text, 1u, strlen(text), file);
                fclose(file);
            }
        }
        free(text);
    }

    memset(&diag, 0, sizeof(diag));
    CHECK(plc_store_load_project(paths, "corrupt", &project, &diag) ==
          PLC_ERR_LOGIC);
}

static void test_deleted_cell_round_trip(PlcStorePaths *paths)
{
    PlcProject project;
    PlcProject loaded;
    PlcDiagnostic diag;

    make_project(&project, "trimmed", 20u);

    /* Place a contact, then delete it the way the editor used to: only the
     * type is cleared while device/address stay behind. */
    project.rungs[0].chain[2].kind = PLC_SLOT_CONTACT;
    project.rungs[0].chain[2].type = PLC_CONTACT_NO;
    project.rungs[0].chain[2].device = PLC_DEV_X;
    project.rungs[0].chain[2].address = 3;
    /* Deleting the slot must leave no residue behind. */
    plc_slot_clear(&project.rungs[0], &project.rungs[0].chain[2]);

    memset(&diag, 0, sizeof(diag));
    CHECK(plc_store_save_project(paths, "trimmed", &project, &diag) == PLC_OK);

    memset(&loaded, 0, sizeof(loaded));
    memset(&diag, 0, sizeof(diag));
    CHECK(plc_store_load_project(paths, "trimmed", &loaded, &diag) == PLC_OK);
    CHECK(loaded.rungs[0].chain[2].kind == PLC_SLOT_EMPTY);

    /* Re-serializing must be byte-identical: the checksum and the JSON must
     * describe the same model. */
    {
        char first[PLC_PROJECT_JSON_BUFFER_SIZE];
        char second[PLC_PROJECT_JSON_BUFFER_SIZE];

        memset(&diag, 0, sizeof(diag));
        CHECK(plc_project_to_json(&project, first, sizeof(first), &diag) ==
              PLC_OK);
        CHECK(plc_project_to_json(&loaded, second, sizeof(second), &diag) ==
              PLC_OK);
        CHECK(strcmp(first, second) == 0);
    }
}

int main(void)
{
    char template[] = "/tmp/plc_store_XXXXXX";
    char *dir;
    PlcStorePaths paths;
    PlcDiagnostic diag;

    dir = mkdtemp(template);
    CHECK(dir != NULL);
    if (dir == NULL) {
        fprintf(stderr, "cannot create temp directory\n");
        return 1;
    }

    plc_store_paths_init(&paths, dir);
    fprintf(stderr, "store dir: %s\n", paths.project_dir);

    test_save_load_round_trip(&paths, dir);
    test_backup_on_overwrite(&paths);
    test_list_and_delete(&paths);
    test_name_validation();
    test_check_space(&paths);
    test_corrupt_file(&paths);
    test_deleted_cell_round_trip(&paths);
    test_list_names_load_each();

    memset(&diag, 0, sizeof(diag));

    if (g_failures != 0) {
        fprintf(stderr, "%d store test(s) failed\n", g_failures);
        return 1;
    }
    printf("all store tests passed\n");
    return 0;
}
