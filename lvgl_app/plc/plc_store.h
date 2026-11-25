#ifndef PLC_STORE_H
#define PLC_STORE_H

#include <stddef.h>
#include <stdint.h>

#include "plc.h"
#include "plc_program.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Persistent project storage.
 *
 * Projects live under a base directory (default /userdata/plc) in a
 * projects/ subdirectory as one JSON file per project. Saves are atomic:
 * write a temporary file, fsync it, rename it over the target, and keep the
 * previous version as a .bak. Loads parse, validate and verify the checksum.
 */

#define PLC_STORE_DEFAULT_DIR "/userdata/plc"
#define PLC_STORE_PROJECT_SUFFIX ".json"
#define PLC_STORE_TMP_SUFFIX ".json.tmp"
#define PLC_STORE_BACKUP_SUFFIX ".json.bak"
#define PLC_STORE_NAME_MAX 32u

typedef struct {
    char dir[128];         /* base directory, e.g. /userdata/plc */
    char project_dir[160]; /* dir + "/projects" */
} PlcStorePaths;

/* Fill dir/project_dir from base_dir; base_dir NULL or empty selects the
 * default /userdata/plc. */
void plc_store_paths_init(PlcStorePaths *paths, const char *base_dir);

/* Reject names that could escape the project directory. */
PlcStatus plc_store_validate_name(const char *name, PlcDiagnostic *diag);

PlcStatus plc_store_save_project(const PlcStorePaths *paths,
                                 const char *name, const PlcProject *project,
                                 PlcDiagnostic *diag);

PlcStatus plc_store_load_project(const PlcStorePaths *paths, const char *name,
                                 PlcProject *project, PlcDiagnostic *diag);

PlcStatus plc_store_delete_project(const PlcStorePaths *paths,
                                   const char *name, PlcDiagnostic *diag);

/* Write project names (without suffix), one per line, into buffer. */
PlcStatus plc_store_list_projects(const PlcStorePaths *paths,
                                  char *buffer, size_t capacity,
                                  PlcDiagnostic *diag);

/* Verify that at least `needed` bytes are free on the filesystem holding
 * path. */
PlcStatus plc_store_check_space(const char *path, uint32_t needed,
                                PlcDiagnostic *diag);

#ifdef __cplusplus
}
#endif

#endif
