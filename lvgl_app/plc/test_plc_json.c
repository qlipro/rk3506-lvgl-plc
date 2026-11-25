#include "plc_json.h"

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

static void test_round_trip(void)
{
    PlcJsonValue *root = plc_json_new_object();
    PlcJsonValue *rungs = plc_json_new_array();
    PlcJsonValue *rung = plc_json_new_object();
    PlcJsonValue *branches = plc_json_new_array();
    PlcJsonValue *branch = plc_json_new_object();
    PlcJsonValue *contacts = plc_json_new_array();
    PlcJsonValue *contact = plc_json_new_object();
    char text[1024];
    PlcJsonValue *parsed;
    PlcDiagnostic diag;

    CHECK(root != NULL);
    plc_json_object_add(root, "format", plc_json_new_string("rk3506-plc"));
    plc_json_object_add(root, "version", plc_json_new_number(1));
    plc_json_object_add(root, "scan_ms", plc_json_new_number(20));
    plc_json_object_add(root, "rungs", rungs);

    plc_json_object_add(rung, "branches", branches);
    plc_json_object_add(rung, "coil", plc_json_new_string("ton"));
    plc_json_array_add(rungs, rung);

    plc_json_object_add(branch, "contacts", contacts);
    plc_json_array_add(branches, branch);

    plc_json_object_add(contact, "type", plc_json_new_string("no"));
    plc_json_object_add(contact, "device", plc_json_new_string("X"));
    plc_json_object_add(contact, "address", plc_json_new_number(0));
    plc_json_array_add(contacts, contact);

    CHECK(plc_json_write(root, text, sizeof(text)) > 0);
    fprintf(stderr, "written: %s\n", text);

    parsed = plc_json_parse(text, &diag);
    CHECK(parsed != NULL);
    CHECK(diag.status == PLC_OK);

    CHECK(plc_json_object_get(parsed, "format") != NULL);
    CHECK(strcmp(plc_json_get_string(plc_json_object_get(parsed, "format")),
                 "rk3506-plc") == 0);
    CHECK(plc_json_get_number(plc_json_object_get(parsed, "version")) == 1.0);
    CHECK(plc_json_get_number(plc_json_object_get(parsed, "scan_ms")) == 20.0);

    CHECK(plc_json_array_size(plc_json_object_get(parsed, "rungs")) == 1u);
    {
        PlcJsonValue *first_rung =
            plc_json_array_at(plc_json_object_get(parsed, "rungs"), 0);
        CHECK(first_rung != NULL);
        CHECK(strcmp(plc_json_get_string(
                   plc_json_object_get(first_rung, "coil")), "ton") == 0);
        CHECK(plc_json_array_size(plc_json_object_get(first_rung, "branches"))
              == 1u);
    }

    plc_json_free(parsed);
    plc_json_free(root);
}

static void test_escapes(void)
{
    PlcJsonValue *value = plc_json_new_string("a\"b\\c\nd\te");
    char text[256];
    PlcJsonValue *parsed;
    PlcDiagnostic diag;

    CHECK(plc_json_write(value, text, sizeof(text)) > 0);
    fprintf(stderr, "escaped: %s\n", text);
    parsed = plc_json_parse(text, &diag);
    CHECK(parsed != NULL);
    CHECK(strcmp(plc_json_get_string(parsed), "a\"b\\c\nd\te") == 0);
    plc_json_free(parsed);
    plc_json_free(value);
}

static void test_unicode_escape(void)
{
    /* The JSON text contains literal \uXXXX escapes; the parser must decode
     * them to the same UTF-8 bytes that the writer emits. */
    PlcDiagnostic diag;
    PlcJsonValue *parsed =
        plc_json_parse("\"\\u4e2d\\u6587\"", &diag);

    CHECK(parsed != NULL);
    CHECK(strcmp(plc_json_get_string(parsed), "\u4e2d\u6587") == 0);
    plc_json_free(parsed);
}

static void test_error_cases(void)
{
    PlcDiagnostic diag;

    CHECK(plc_json_parse("{\"a\": }", &diag) == NULL);
    CHECK(diag.status == PLC_ERR_SYNTAX);

    CHECK(plc_json_parse("[1, 2", &diag) == NULL);
    CHECK(diag.status == PLC_ERR_SYNTAX);

    CHECK(plc_json_parse("{\"a\" 1}", &diag) == NULL);
    CHECK(diag.status == PLC_ERR_SYNTAX);

    CHECK(plc_json_parse("{a:1}", &diag) == NULL);
    CHECK(diag.status == PLC_ERR_SYNTAX);

    CHECK(plc_json_parse("{\"a\":1} trailing", &diag) == NULL);
    CHECK(diag.status == PLC_ERR_SYNTAX);

    CHECK(plc_json_parse("{\"a\":\"unterminated", &diag) == NULL);
    CHECK(diag.status == PLC_ERR_SYNTAX);
}

static void test_null_and_bool(void)
{
    PlcDiagnostic diag;
    PlcJsonValue *parsed = plc_json_parse("null", &diag);

    CHECK(parsed != NULL);
    CHECK(parsed->type == PLC_JSON_NULL);
    plc_json_free(parsed);

    parsed = plc_json_parse("true", &diag);
    CHECK(parsed != NULL);
    CHECK(plc_json_get_bool(parsed) == 1);
    plc_json_free(parsed);

    parsed = plc_json_parse("false", &diag);
    CHECK(parsed != NULL);
    CHECK(plc_json_get_bool(parsed) == 0);
    plc_json_free(parsed);
}

static void test_nested_arrays(void)
{
    PlcDiagnostic diag;
    PlcJsonValue *parsed = plc_json_parse("[[1,2],[3,[4,5]]]", &diag);

    CHECK(parsed != NULL);
    CHECK(plc_json_array_size(parsed) == 2u);
    CHECK(plc_json_array_size(plc_json_array_at(parsed, 0)) == 2u);
    CHECK(plc_json_array_size(plc_json_array_at(parsed, 1)) == 2u);
    CHECK(plc_json_get_number(plc_json_array_at(plc_json_array_at(parsed, 1),
                                                 0)) == 3.0);
    CHECK(plc_json_array_size(plc_json_array_at(
              plc_json_array_at(parsed, 1), 1)) == 2u);
    CHECK(plc_json_get_number(plc_json_array_at(
              plc_json_array_at(plc_json_array_at(parsed, 1), 1), 1)) == 5.0);
    plc_json_free(parsed);
}

int main(void)
{
    test_round_trip();
    test_escapes();
    test_unicode_escape();
    test_error_cases();
    test_null_and_bool();
    test_nested_arrays();

    if (g_failures != 0) {
        fprintf(stderr, "%d JSON test(s) failed\n", g_failures);
        return 1;
    }
    printf("all JSON tests passed\n");
    return 0;
}
