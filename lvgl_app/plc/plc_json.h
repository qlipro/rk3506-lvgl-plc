#ifndef PLC_JSON_H
#define PLC_JSON_H

#include <stddef.h>
#include <stdint.h>

#include "plc.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Minimal JSON value tree.
 *
 * The board rootfs has no JSON library, so the PLC project layer owns a
 * small, self-contained parser/writer. It supports the JSON subset needed to
 * describe a ladder project: objects, arrays, strings (with standard
 * escapes), numbers, booleans and null.
 */

typedef enum {
    PLC_JSON_NULL = 0,
    PLC_JSON_BOOL,
    PLC_JSON_NUMBER,
    PLC_JSON_STRING,
    PLC_JSON_ARRAY,
    PLC_JSON_OBJECT
} PlcJsonType;

typedef struct PlcJsonValue PlcJsonValue;

struct PlcJsonValue {
    PlcJsonType type;
    union {
        int boolean;
        double number;
        char *string;              /* malloc'd, NUL-terminated */
        struct {
            PlcJsonValue **items;  /* malloc'd array */
            size_t count;
        } array;
        struct {
            char **keys;           /* malloc'd array of malloc'd strings */
            PlcJsonValue **values; /* malloc'd array */
            size_t count;
        } object;
    } u;
};

/* Parse text into a malloc'd tree. Returns NULL on error and fills diag. */
PlcJsonValue *plc_json_parse(const char *text, PlcDiagnostic *diag);
void plc_json_free(PlcJsonValue *value);

/* Serialize to a NUL-terminated buffer. Returns bytes written (excluding the
 * terminator) or -1 if the buffer is too small or the value is invalid. */
int plc_json_write(const PlcJsonValue *value, char *buffer, size_t capacity);

/* Builders. The caller owns the result; release with plc_json_free(). */
PlcJsonValue *plc_json_new_null(void);
PlcJsonValue *plc_json_new_bool(int value);
PlcJsonValue *plc_json_new_number(double value);
PlcJsonValue *plc_json_new_string(const char *value);
PlcJsonValue *plc_json_new_array(void);
PlcJsonValue *plc_json_new_object(void);
void plc_json_object_add(PlcJsonValue *object, const char *key,
                         PlcJsonValue *value);
void plc_json_array_add(PlcJsonValue *array, PlcJsonValue *value);

/* Accessors. Return NULL / 0 / false on a type mismatch. */
PlcJsonValue *plc_json_object_get(const PlcJsonValue *object, const char *key);
const char *plc_json_get_string(const PlcJsonValue *value);
double plc_json_get_number(const PlcJsonValue *value);
int plc_json_get_bool(const PlcJsonValue *value);
size_t plc_json_array_size(const PlcJsonValue *value);
PlcJsonValue *plc_json_array_at(const PlcJsonValue *value, size_t index);

#ifdef __cplusplus
}
#endif

#endif
