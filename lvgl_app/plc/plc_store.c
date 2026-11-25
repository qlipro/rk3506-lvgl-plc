#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "plc_store.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <unistd.h>

static void set_diag(PlcDiagnostic *diag, PlcStatus status, uint32_t line,
                     const char *fmt, ...)
{
    va_list args;

    if (diag == NULL) {
        return;
    }
    diag->status = status;
    diag->line = line;
    va_start(args, fmt);
    (void)vsnprintf(diag->message, sizeof(diag->message), fmt, args);
    va_end(args);
}

void plc_store_paths_init(PlcStorePaths *paths, const char *base_dir)
{
    if (paths == NULL) {
        return;
    }
    memset(paths, 0, sizeof(*paths));
    if (base_dir == NULL || base_dir[0] == '\0') {
        (void)snprintf(paths->dir, sizeof(paths->dir), "%s",
                       PLC_STORE_DEFAULT_DIR);
    } else {
        (void)snprintf(paths->dir, sizeof(paths->dir), "%s", base_dir);
    }
    (void)snprintf(paths->project_dir, sizeof(paths->project_dir), "%s/projects",
                   paths->dir);
}

PlcStatus plc_store_validate_name(const char *name, PlcDiagnostic *diag)
{
    size_t length;
    size_t i;

    if (name == NULL || name[0] == '\0') {
        set_diag(diag, PLC_ERR_ARGUMENT, 0, "project name is empty");
        return PLC_ERR_ARGUMENT;
    }
    length = strlen(name);
    if (length > PLC_STORE_NAME_MAX) {
        set_diag(diag, PLC_ERR_ARGUMENT, 0, "project name is too long");
        return PLC_ERR_ARGUMENT;
    }
    for (i = 0; i < length; ++i) {
        char c = name[i];

        if (!(isalnum((unsigned char)c) || c == '_' || c == '-')) {
            set_diag(diag, PLC_ERR_ARGUMENT, 0,
                     "project name contains an invalid character '%c'", c);
            return PLC_ERR_ARGUMENT;
        }
    }
    return PLC_OK;
}

static void build_path(char *out, size_t capacity, const char *dir,
                       const char *name, const char *suffix)
{
    (void)snprintf(out, capacity, "%s/%s%s", dir, name, suffix);
}

/* Create every directory component of path (like mkdir -p). */
static PlcStatus ensure_dir(const char *path, PlcDiagnostic *diag)
{
    char buffer[256];
    size_t length;
    size_t i;

    length = strlen(path);
    if (length == 0u || length + 1u > sizeof(buffer)) {
        set_diag(diag, PLC_ERR_ARGUMENT, 0, "directory path is invalid");
        return PLC_ERR_ARGUMENT;
    }
    memcpy(buffer, path, length + 1u);
    if (buffer[length - 1u] == '/') {
        buffer[length - 1u] = '\0';
        --length;
    }

    for (i = 1u; i < length; ++i) {
        if (buffer[i] == '/') {
            buffer[i] = '\0';
            if (mkdir(buffer, 0755) != 0 && errno != EEXIST) {
                set_diag(diag, PLC_ERR_ARGUMENT, 0,
                         "cannot create directory %s", buffer);
                return PLC_ERR_ARGUMENT;
            }
            buffer[i] = '/';
        }
    }
    if (mkdir(buffer, 0755) != 0 && errno != EEXIST) {
        set_diag(diag, PLC_ERR_ARGUMENT, 0, "cannot create directory %s",
                 buffer);
        return PLC_ERR_ARGUMENT;
    }
    return PLC_OK;
}

PlcStatus plc_store_check_space(const char *path, uint32_t needed,
                                PlcDiagnostic *diag)
{
    struct statfs stats;
    uint64_t free_bytes;

    if (path == NULL) {
        set_diag(diag, PLC_ERR_ARGUMENT, 0, "path is null");
        return PLC_ERR_ARGUMENT;
    }
    if (statfs(path, &stats) != 0) {
        set_diag(diag, PLC_ERR_ARGUMENT, 0,
                 "cannot query filesystem for %s", path);
        return PLC_ERR_ARGUMENT;
    }
    free_bytes = (uint64_t)stats.f_bavail * (uint64_t)stats.f_bsize;
    if (free_bytes < (uint64_t)needed) {
        set_diag(diag, PLC_ERR_ARGUMENT, 0,
                 "insufficient space: %llu bytes free, %u needed",
                 (unsigned long long)free_bytes, (unsigned)needed);
        return PLC_ERR_ARGUMENT;
    }
    return PLC_OK;
}

PlcStatus plc_store_save_project(const PlcStorePaths *paths, const char *name,
                                 const PlcProject *project,
                                 PlcDiagnostic *diag)
{
    char final_path[256];
    char tmp_path[256];
    char backup_path[256];
    char *buffer;
    FILE *file;
    size_t length;
    PlcStatus status;

    if (paths == NULL || name == NULL || project == NULL) {
        set_diag(diag, PLC_ERR_ARGUMENT, 0,
                 "paths, name or project is null");
        return PLC_ERR_ARGUMENT;
    }
    status = plc_store_validate_name(name, diag);
    if (status != PLC_OK) {
        return status;
    }

    status = ensure_dir(paths->project_dir, diag);
    if (status != PLC_OK) {
        return status;
    }

    build_path(final_path, sizeof(final_path), paths->project_dir, name,
               PLC_STORE_PROJECT_SUFFIX);
    build_path(tmp_path, sizeof(tmp_path), paths->project_dir, name,
               PLC_STORE_TMP_SUFFIX);
    build_path(backup_path, sizeof(backup_path), paths->project_dir, name,
               PLC_STORE_BACKUP_SUFFIX);

    /* Reserve room for the JSON plus the temporary and backup copies. */
    status = plc_store_check_space(paths->project_dir,
                                   PLC_PROJECT_JSON_BUFFER_SIZE + 8192u,
                                   diag);
    if (status != PLC_OK) {
        return status;
    }

    buffer = (char *)malloc(PLC_PROJECT_JSON_BUFFER_SIZE);
    if (buffer == NULL) {
        set_diag(diag, PLC_ERR_OPERAND, 0, "out of memory");
        return PLC_ERR_OPERAND;
    }
    status = plc_project_to_json(project, buffer,
                                 PLC_PROJECT_JSON_BUFFER_SIZE, diag);
    if (status != PLC_OK) {
        free(buffer);
        return status;
    }

    /* Write the temporary file first. */
    file = fopen(tmp_path, "wb");
    if (file == NULL) {
        set_diag(diag, PLC_ERR_ARGUMENT, 0, "cannot open %s for writing",
                 tmp_path);
        free(buffer);
        return PLC_ERR_ARGUMENT;
    }
    length = strlen(buffer);
    if (fwrite(buffer, 1u, length, file) != length) {
        set_diag(diag, PLC_ERR_ARGUMENT, 0, "short write to %s", tmp_path);
        fclose(file);
        free(buffer);
        return PLC_ERR_ARGUMENT;
    }
    if (fflush(file) != 0) {
        set_diag(diag, PLC_ERR_ARGUMENT, 0, "cannot flush %s", tmp_path);
        fclose(file);
        free(buffer);
        return PLC_ERR_ARGUMENT;
    }
    if (fsync(fileno(file)) != 0) {
        set_diag(diag, PLC_ERR_ARGUMENT, 0, "cannot fsync %s", tmp_path);
        fclose(file);
        free(buffer);
        return PLC_ERR_ARGUMENT;
    }
    fclose(file);

    /* Keep the previous version as a backup before replacing it. */
    if (access(final_path, F_OK) == 0) {
        if (rename(final_path, backup_path) != 0) {
            set_diag(diag, PLC_ERR_ARGUMENT, 0, "cannot back up %s",
                     final_path);
            remove(tmp_path);
            free(buffer);
            return PLC_ERR_ARGUMENT;
        }
    }

    /* Atomic replace. */
    if (rename(tmp_path, final_path) != 0) {
        set_diag(diag, PLC_ERR_ARGUMENT, 0, "cannot replace %s", final_path);
        free(buffer);
        return PLC_ERR_ARGUMENT;
    }

    /* Make the rename durable. */
    {
        int dir_fd = open(paths->project_dir, O_RDONLY | O_DIRECTORY);

        if (dir_fd >= 0) {
            (void)fsync(dir_fd);
            close(dir_fd);
        }
    }

    free(buffer);
    return PLC_OK;
}

PlcStatus plc_store_load_project(const PlcStorePaths *paths, const char *name,
                                 PlcProject *project, PlcDiagnostic *diag)
{
    char path[256];
    FILE *file;
    long size;
    char *buffer;
    PlcStatus status;

    if (paths == NULL || name == NULL || project == NULL) {
        set_diag(diag, PLC_ERR_ARGUMENT, 0,
                 "paths, name or project is null");
        return PLC_ERR_ARGUMENT;
    }
    status = plc_store_validate_name(name, diag);
    if (status != PLC_OK) {
        return status;
    }

    build_path(path, sizeof(path), paths->project_dir, name,
               PLC_STORE_PROJECT_SUFFIX);
    file = fopen(path, "rb");
    if (file == NULL) {
        set_diag(diag, PLC_ERR_ARGUMENT, 0, "cannot open project %s", path);
        return PLC_ERR_ARGUMENT;
    }
    if (fseek(file, 0L, SEEK_END) != 0) {
        fclose(file);
        set_diag(diag, PLC_ERR_ARGUMENT, 0, "cannot seek %s", path);
        return PLC_ERR_ARGUMENT;
    }
    size = ftell(file);
    if (size < 0L || size > (long)PLC_PROJECT_JSON_BUFFER_SIZE) {
        fclose(file);
        set_diag(diag, PLC_ERR_ARGUMENT, 0,
                 "project file %s has an invalid size", path);
        return PLC_ERR_ARGUMENT;
    }
    if (fseek(file, 0L, SEEK_SET) != 0) {
        fclose(file);
        set_diag(diag, PLC_ERR_ARGUMENT, 0, "cannot rewind %s", path);
        return PLC_ERR_ARGUMENT;
    }

    buffer = (char *)malloc((size_t)size + 1u);
    if (buffer == NULL) {
        fclose(file);
        set_diag(diag, PLC_ERR_OPERAND, 0, "out of memory");
        return PLC_ERR_OPERAND;
    }
    if (size > 0L &&
        fread(buffer, 1u, (size_t)size, file) != (size_t)size) {
        free(buffer);
        fclose(file);
        set_diag(diag, PLC_ERR_ARGUMENT, 0, "short read from %s", path);
        return PLC_ERR_ARGUMENT;
    }
    buffer[size] = '\0';
    fclose(file);

    status = plc_project_from_json(project, buffer, diag);
    free(buffer);
    return status;
}

PlcStatus plc_store_delete_project(const PlcStorePaths *paths,
                                   const char *name, PlcDiagnostic *diag)
{
    char path[256];
    char backup_path[256];
    PlcStatus status;

    if (paths == NULL || name == NULL) {
        set_diag(diag, PLC_ERR_ARGUMENT, 0, "paths or name is null");
        return PLC_ERR_ARGUMENT;
    }
    status = plc_store_validate_name(name, diag);
    if (status != PLC_OK) {
        return status;
    }

    build_path(path, sizeof(path), paths->project_dir, name,
               PLC_STORE_PROJECT_SUFFIX);
    build_path(backup_path, sizeof(backup_path), paths->project_dir, name,
               PLC_STORE_BACKUP_SUFFIX);

    if (remove(path) != 0) {
        set_diag(diag, PLC_ERR_ARGUMENT, 0, "cannot delete %s", path);
        return PLC_ERR_ARGUMENT;
    }
    remove(backup_path);
    return PLC_OK;
}

PlcStatus plc_store_list_projects(const PlcStorePaths *paths,
                                  char *buffer, size_t capacity,
                                  PlcDiagnostic *diag)
{
    DIR *dir;
    struct dirent *entry;
    size_t used = 0u;
    size_t suffix_length;

    if (paths == NULL || buffer == NULL || capacity == 0u) {
        set_diag(diag, PLC_ERR_ARGUMENT, 0, "paths or buffer is null");
        return PLC_ERR_ARGUMENT;
    }
    buffer[0] = '\0';

    dir = opendir(paths->project_dir);
    if (dir == NULL) {
        /* A missing directory simply means there are no projects yet. */
        return PLC_OK;
    }

    suffix_length = strlen(PLC_STORE_PROJECT_SUFFIX);
    while ((entry = readdir(dir)) != NULL) {
        const char *filename = entry->d_name;
        size_t length = strlen(filename);
        size_t name_length;

        if (length <= suffix_length ||
            strcmp(filename + length - suffix_length,
                   PLC_STORE_PROJECT_SUFFIX) != 0) {
            continue;
        }
        name_length = length - suffix_length;
        if (used + name_length + 2u > capacity) {
            break;
        }
        memcpy(buffer + used, filename, name_length);
        buffer[used + name_length] = '\n';
        used += name_length + 1u;
    }
    closedir(dir);
    buffer[used] = '\0';
    return PLC_OK;
}
