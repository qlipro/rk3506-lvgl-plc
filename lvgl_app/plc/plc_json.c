#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "plc_json.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- diagnostics ---------- */

static uint32_t line_at(const char *text, size_t pos)
{
    uint32_t line = 1u;
    size_t i;

    for (i = 0; i < pos && text[i] != '\0'; ++i) {
        if (text[i] == '\n') {
            ++line;
        }
    }
    return line;
}

/* ---------- small helpers ---------- */

static char *dup_string(const char *text)
{
    size_t length = strlen(text) + 1u;
    char *copy = (char *)malloc(length);

    if (copy != NULL) {
        memcpy(copy, text, length);
    }
    return copy;
}

static PlcJsonValue *new_node(PlcJsonType type)
{
    PlcJsonValue *node = (PlcJsonValue *)calloc(1u, sizeof(*node));

    if (node != NULL) {
        node->type = type;
    }
    return node;
}

/* ---------- builders ---------- */

PlcJsonValue *plc_json_new_null(void)
{
    return new_node(PLC_JSON_NULL);
}

PlcJsonValue *plc_json_new_bool(int value)
{
    PlcJsonValue *node = new_node(PLC_JSON_BOOL);

    if (node != NULL) {
        node->u.boolean = value != 0 ? 1 : 0;
    }
    return node;
}

PlcJsonValue *plc_json_new_number(double value)
{
    PlcJsonValue *node = new_node(PLC_JSON_NUMBER);

    if (node != NULL) {
        node->u.number = value;
    }
    return node;
}

PlcJsonValue *plc_json_new_string(const char *value)
{
    PlcJsonValue *node = new_node(PLC_JSON_STRING);

    if (node != NULL) {
        node->u.string = dup_string(value != NULL ? value : "");
    }
    return node;
}

PlcJsonValue *plc_json_new_array(void)
{
    return new_node(PLC_JSON_ARRAY);
}

PlcJsonValue *plc_json_new_object(void)
{
    return new_node(PLC_JSON_OBJECT);
}

void plc_json_object_add(PlcJsonValue *object, const char *key,
                         PlcJsonValue *value)
{
    size_t count;
    char **new_keys;
    PlcJsonValue **new_values;

    if (object == NULL || object->type != PLC_JSON_OBJECT ||
        key == NULL || value == NULL) {
        return;
    }

    count = object->u.object.count;
    new_keys = (char **)realloc(object->u.object.keys,
                                (count + 1u) * sizeof(*new_keys));
    if (new_keys == NULL) {
        return;
    }
    new_values = (PlcJsonValue **)realloc(object->u.object.values,
                                          (count + 1u) * sizeof(*new_values));
    if (new_values == NULL) {
        /* Put the key array back to its previous size where possible. */
        char **old_keys = (char **)realloc(new_keys,
                                           count * sizeof(*old_keys));
        object->u.object.keys = (old_keys != NULL) ? old_keys : new_keys;
        return;
    }

    object->u.object.keys = new_keys;
    object->u.object.values = new_values;
    object->u.object.keys[count] = dup_string(key);
    object->u.object.values[count] = value;
    object->u.object.count = count + 1u;
}

void plc_json_array_add(PlcJsonValue *array, PlcJsonValue *value)
{
    size_t count;
    PlcJsonValue **new_items;

    if (array == NULL || array->type != PLC_JSON_ARRAY || value == NULL) {
        return;
    }

    count = array->u.array.count;
    new_items = (PlcJsonValue **)realloc(array->u.array.items,
                                         (count + 1u) * sizeof(*new_items));
    if (new_items == NULL) {
        return;
    }
    array->u.array.items = new_items;
    array->u.array.items[count] = value;
    array->u.array.count = count + 1u;
}

/* ---------- free ---------- */

void plc_json_free(PlcJsonValue *value)
{
    size_t i;

    if (value == NULL) {
        return;
    }
    switch (value->type) {
    case PLC_JSON_STRING:
        free(value->u.string);
        break;
    case PLC_JSON_ARRAY:
        for (i = 0; i < value->u.array.count; ++i) {
            plc_json_free(value->u.array.items[i]);
        }
        free(value->u.array.items);
        break;
    case PLC_JSON_OBJECT:
        for (i = 0; i < value->u.object.count; ++i) {
            free(value->u.object.keys[i]);
            plc_json_free(value->u.object.values[i]);
        }
        free(value->u.object.keys);
        free(value->u.object.values);
        break;
    case PLC_JSON_NULL:
    case PLC_JSON_BOOL:
    case PLC_JSON_NUMBER:
        break;
    default:
        break;
    }
    free(value);
}

/* ---------- parser ---------- */

typedef struct {
    const char *text;
    size_t length;
    size_t pos;
    PlcDiagnostic *diag;
} PlcJsonParser;

static void parser_error(PlcJsonParser *parser, PlcStatus status,
                         const char *fmt, ...)
{
    va_list args;

    if (parser->diag == NULL) {
        return;
    }
    parser->diag->status = status;
    parser->diag->line = line_at(parser->text, parser->pos);
    va_start(args, fmt);
    (void)vsnprintf(parser->diag->message, sizeof(parser->diag->message),
                    fmt, args);
    va_end(args);
}

static void skip_whitespace(PlcJsonParser *parser)
{
    while (parser->pos < parser->length) {
        char c = parser->text[parser->pos];

        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            ++parser->pos;
        } else {
            break;
        }
    }
}

static int peek(const PlcJsonParser *parser)
{
    if (parser->pos >= parser->length) {
        return '\0';
    }
    return (unsigned char)parser->text[parser->pos];
}

static int take(PlcJsonParser *parser)
{
    if (parser->pos >= parser->length) {
        return '\0';
    }
    return (unsigned char)parser->text[parser->pos++];
}

static int strbuf_push(char **buffer, size_t *capacity, size_t *length,
                       char c)
{
    if (*length + 1u >= *capacity) {
        size_t new_capacity = *capacity * 2u;
        char *grown = (char *)realloc(*buffer, new_capacity);

        if (grown == NULL) {
            return -1;
        }
        *buffer = grown;
        *capacity = new_capacity;
    }
    (*buffer)[(*length)++] = c;
    return 0;
}

static size_t utf8_encode(unsigned int codepoint, char *out)
{
    if (codepoint < 0x80u) {
        out[0] = (char)codepoint;
        return 1u;
    }
    if (codepoint < 0x800u) {
        out[0] = (char)(0xC0u | (codepoint >> 6));
        out[1] = (char)(0x80u | (codepoint & 0x3Fu));
        return 2u;
    }
    if (codepoint < 0x10000u) {
        out[0] = (char)(0xE0u | (codepoint >> 12));
        out[1] = (char)(0x80u | ((codepoint >> 6) & 0x3Fu));
        out[2] = (char)(0x80u | (codepoint & 0x3Fu));
        return 3u;
    }
    out[0] = (char)(0xF0u | (codepoint >> 18));
    out[1] = (char)(0x80u | ((codepoint >> 12) & 0x3Fu));
    out[2] = (char)(0x80u | ((codepoint >> 6) & 0x3Fu));
    out[3] = (char)(0x80u | (codepoint & 0x3Fu));
    return 4u;
}

static char *parse_string(PlcJsonParser *parser)
{
    char *out;
    size_t capacity = 16u;
    size_t length = 0u;

    if (take(parser) != '"') {
        parser_error(parser, PLC_ERR_SYNTAX, "expected '\"'");
        return NULL;
    }

    out = (char *)malloc(capacity);
    if (out == NULL) {
        parser_error(parser, PLC_ERR_OPERAND, "out of memory");
        return NULL;
    }

    for (;;) {
        unsigned char c;

        if (parser->pos >= parser->length) {
            free(out);
            parser_error(parser, PLC_ERR_SYNTAX, "unterminated string");
            return NULL;
        }
        c = (unsigned char)parser->text[parser->pos++];

        if (c == '"') {
            out[length] = '\0';
            return out;
        }
        if (c == '\\') {
            unsigned char escape;

            if (parser->pos >= parser->length) {
                free(out);
                parser_error(parser, PLC_ERR_SYNTAX, "unterminated escape");
                return NULL;
            }
            escape = (unsigned char)parser->text[parser->pos++];
            switch (escape) {
            case '"':
                c = '"';
                break;
            case '\\':
                c = '\\';
                break;
            case '/':
                c = '/';
                break;
            case 'b':
                c = '\b';
                break;
            case 'f':
                c = '\f';
                break;
            case 'n':
                c = '\n';
                break;
            case 'r':
                c = '\r';
                break;
            case 't':
                c = '\t';
                break;
            case 'u': {
                unsigned int codepoint = 0u;
                int i;

                for (i = 0; i < 4; ++i) {
                    unsigned char hex;

                    if (parser->pos >= parser->length) {
                        free(out);
                        parser_error(parser, PLC_ERR_SYNTAX,
                                     "bad \\u escape");
                        return NULL;
                    }
                    hex = (unsigned char)parser->text[parser->pos++];
                    codepoint <<= 4u;
                    if (hex >= '0' && hex <= '9') {
                        codepoint |= (unsigned int)(hex - '0');
                    } else if (hex >= 'a' && hex <= 'f') {
                        codepoint |= (unsigned int)(hex - 'a' + 10);
                    } else if (hex >= 'A' && hex <= 'F') {
                        codepoint |= (unsigned int)(hex - 'A' + 10);
                    } else {
                        free(out);
                        parser_error(parser, PLC_ERR_SYNTAX,
                                     "bad \\u hex digit");
                        return NULL;
                    }
                }
                {
                    char utf8[4];
                    size_t ulen = utf8_encode(codepoint, utf8);
                    size_t j;

                    for (j = 0; j < ulen; ++j) {
                        if (strbuf_push(&out, &capacity, &length,
                                        utf8[j]) != 0) {
                            free(out);
                            parser_error(parser, PLC_ERR_OPERAND,
                                         "out of memory");
                            return NULL;
                        }
                    }
                }
                continue;
            }
            default:
                free(out);
                parser_error(parser, PLC_ERR_SYNTAX,
                             "invalid escape '\\%c'", (char)escape);
                return NULL;
            }
        } else if (c < 0x20u) {
            free(out);
            parser_error(parser, PLC_ERR_SYNTAX,
                         "control character in string");
            return NULL;
        }

        if (strbuf_push(&out, &capacity, &length, (char)c) != 0) {
            free(out);
            parser_error(parser, PLC_ERR_OPERAND, "out of memory");
            return NULL;
        }
    }
}

static PlcJsonValue *parse_number(PlcJsonParser *parser)
{
    size_t start = parser->pos;
    char buffer[64];
    size_t length;

    if (peek(parser) == '-') {
        ++parser->pos;
    }
    if (!isdigit(peek(parser))) {
        parser_error(parser, PLC_ERR_SYNTAX, "invalid number");
        return NULL;
    }
    while (parser->pos < parser->length) {
        char c = parser->text[parser->pos];

        if (isdigit((unsigned char)c) || c == '.' || c == 'e' || c == 'E' ||
            c == '+' || c == '-') {
            ++parser->pos;
        } else {
            break;
        }
    }
    length = parser->pos - start;
    if (length >= sizeof(buffer)) {
        parser_error(parser, PLC_ERR_SYNTAX, "number too long");
        return NULL;
    }
    memcpy(buffer, parser->text + start, length);
    buffer[length] = '\0';

    {
        PlcJsonValue *node = plc_json_new_number(strtod(buffer, NULL));

        if (node == NULL) {
            parser_error(parser, PLC_ERR_OPERAND, "out of memory");
        }
        return node;
    }
}

static PlcJsonValue *parse_literal(PlcJsonParser *parser, const char *literal,
                                   PlcJsonType type, int boolean)
{
    size_t length = strlen(literal);

    if (parser->pos + length > parser->length ||
        strncmp(parser->text + parser->pos, literal, length) != 0) {
        parser_error(parser, PLC_ERR_SYNTAX, "invalid literal");
        return NULL;
    }
    parser->pos += length;
    if (type == PLC_JSON_BOOL) {
        return plc_json_new_bool(boolean);
    }
    return plc_json_new_null();
}

static PlcJsonValue *parse_value(PlcJsonParser *parser);

static PlcJsonValue *parse_object(PlcJsonParser *parser)
{
    PlcJsonValue *object;

    take(parser); /* '{' */
    object = plc_json_new_object();
    if (object == NULL) {
        parser_error(parser, PLC_ERR_OPERAND, "out of memory");
        return NULL;
    }

    skip_whitespace(parser);
    if (peek(parser) == '}') {
        take(parser);
        return object;
    }

    for (;;) {
        char *key;
        PlcJsonValue *value;
        int c;

        skip_whitespace(parser);
        if (peek(parser) != '"') {
            plc_json_free(object);
            parser_error(parser, PLC_ERR_SYNTAX, "expected object key");
            return NULL;
        }
        key = parse_string(parser);
        if (key == NULL) {
            plc_json_free(object);
            return NULL;
        }
        skip_whitespace(parser);
        if (take(parser) != ':') {
            free(key);
            plc_json_free(object);
            parser_error(parser, PLC_ERR_SYNTAX, "expected ':'");
            return NULL;
        }
        value = parse_value(parser);
        if (value == NULL) {
            free(key);
            plc_json_free(object);
            return NULL;
        }
        plc_json_object_add(object, key, value);
        free(key);

        skip_whitespace(parser);
        c = take(parser);
        if (c == ',') {
            continue;
        }
        if (c == '}') {
            break;
        }
        plc_json_free(object);
        parser_error(parser, PLC_ERR_SYNTAX, "expected ',' or '}'");
        return NULL;
    }
    return object;
}

static PlcJsonValue *parse_array(PlcJsonParser *parser)
{
    PlcJsonValue *array;

    take(parser); /* '[' */
    array = plc_json_new_array();
    if (array == NULL) {
        parser_error(parser, PLC_ERR_OPERAND, "out of memory");
        return NULL;
    }

    skip_whitespace(parser);
    if (peek(parser) == ']') {
        take(parser);
        return array;
    }

    for (;;) {
        PlcJsonValue *value;
        int c;

        value = parse_value(parser);
        if (value == NULL) {
            plc_json_free(array);
            return NULL;
        }
        plc_json_array_add(array, value);

        skip_whitespace(parser);
        c = take(parser);
        if (c == ',') {
            continue;
        }
        if (c == ']') {
            break;
        }
        plc_json_free(array);
        parser_error(parser, PLC_ERR_SYNTAX, "expected ',' or ']'");
        return NULL;
    }
    return array;
}

static PlcJsonValue *parse_value(PlcJsonParser *parser)
{
    int c;

    skip_whitespace(parser);
    c = peek(parser);
    switch (c) {
    case '{':
        return parse_object(parser);
    case '[':
        return parse_array(parser);
    case '"': {
        char *text = parse_string(parser);
        PlcJsonValue *node;

        if (text == NULL) {
            return NULL;
        }
        node = plc_json_new_string(text);
        free(text);
        return node;
    }
    case 't':
        return parse_literal(parser, "true", PLC_JSON_BOOL, 1);
    case 'f':
        return parse_literal(parser, "false", PLC_JSON_BOOL, 0);
    case 'n':
        return parse_literal(parser, "null", PLC_JSON_NULL, 0);
    default:
        if (c == '-' || (c >= '0' && c <= '9')) {
            return parse_number(parser);
        }
        parser_error(parser, PLC_ERR_SYNTAX,
                     "unexpected character '%c'", c != '\0' ? (char)c : '?');
        return NULL;
    }
}

PlcJsonValue *plc_json_parse(const char *text, PlcDiagnostic *diag)
{
    PlcJsonParser parser;
    PlcJsonValue *root;

    if (text == NULL) {
        if (diag != NULL) {
            diag->status = PLC_ERR_ARGUMENT;
            diag->line = 0u;
            diag->message[0] = '\0';
            (void)strcpy(diag->message, "source is null");
        }
        return NULL;
    }

    parser.text = text;
    parser.length = strlen(text);
    parser.pos = 0u;
    parser.diag = diag;

    root = parse_value(&parser);
    if (root == NULL) {
        return NULL;
    }
    skip_whitespace(&parser);
    if (parser.pos != parser.length) {
        plc_json_free(root);
        parser_error(&parser, PLC_ERR_SYNTAX,
                     "trailing characters after JSON value");
        return NULL;
    }
    if (diag != NULL) {
        diag->status = PLC_OK;
    }
    return root;
}

/* ---------- writer ---------- */

static int append_text(char *buffer, size_t capacity, size_t *used,
                       const char *text)
{
    size_t length = strlen(text);

    if (*used + length + 1u > capacity) {
        return -1;
    }
    memcpy(buffer + *used, text, length);
    *used += length;
    return 0;
}

static int append_char(char *buffer, size_t capacity, size_t *used, char c)
{
    if (*used + 1u + 1u > capacity) {
        return -1;
    }
    buffer[(*used)++] = c;
    return 0;
}

static int write_string(const char *text, char *buffer, size_t capacity,
                        size_t *used)
{
    const char *p;

    if (append_char(buffer, capacity, used, '"') != 0) {
        return -1;
    }
    for (p = text; *p != '\0'; ++p) {
        unsigned char c = (unsigned char)*p;
        const char *escape = NULL;

        switch (c) {
        case '"':
            escape = "\\\"";
            break;
        case '\\':
            escape = "\\\\";
            break;
        case '\b':
            escape = "\\b";
            break;
        case '\f':
            escape = "\\f";
            break;
        case '\n':
            escape = "\\n";
            break;
        case '\r':
            escape = "\\r";
            break;
        case '\t':
            escape = "\\t";
            break;
        default:
            break;
        }
        if (escape != NULL) {
            if (append_text(buffer, capacity, used, escape) != 0) {
                return -1;
            }
        } else if (c < 0x20u) {
            char hex[8];

            (void)snprintf(hex, sizeof(hex), "\\u%04x", c);
            if (append_text(buffer, capacity, used, hex) != 0) {
                return -1;
            }
        } else {
            if (append_char(buffer, capacity, used, (char)c) != 0) {
                return -1;
            }
        }
    }
    if (append_char(buffer, capacity, used, '"') != 0) {
        return -1;
    }
    return 0;
}

static int write_value(const PlcJsonValue *value, char *buffer,
                       size_t capacity, size_t *used)
{
    size_t i;

    if (value == NULL) {
        return 0;
    }
    switch (value->type) {
    case PLC_JSON_NULL:
        return append_text(buffer, capacity, used, "null");
    case PLC_JSON_BOOL:
        return append_text(buffer, capacity, used,
                           value->u.boolean != 0 ? "true" : "false");
    case PLC_JSON_NUMBER: {
        char number[32];

        (void)snprintf(number, sizeof(number), "%.10g", value->u.number);
        return append_text(buffer, capacity, used, number);
    }
    case PLC_JSON_STRING:
        return write_string(value->u.string != NULL ? value->u.string : "",
                            buffer, capacity, used);
    case PLC_JSON_ARRAY:
        if (append_char(buffer, capacity, used, '[') != 0) {
            return -1;
        }
        for (i = 0; i < value->u.array.count; ++i) {
            if (i > 0u && append_char(buffer, capacity, used, ',') != 0) {
                return -1;
            }
            if (write_value(value->u.array.items[i], buffer, capacity,
                            used) != 0) {
                return -1;
            }
        }
        return append_char(buffer, capacity, used, ']');
    case PLC_JSON_OBJECT:
        if (append_char(buffer, capacity, used, '{') != 0) {
            return -1;
        }
        for (i = 0; i < value->u.object.count; ++i) {
            if (i > 0u && append_char(buffer, capacity, used, ',') != 0) {
                return -1;
            }
            if (write_string(value->u.object.keys[i], buffer, capacity,
                             used) != 0) {
                return -1;
            }
            if (append_char(buffer, capacity, used, ':') != 0) {
                return -1;
            }
            if (write_value(value->u.object.values[i], buffer, capacity,
                            used) != 0) {
                return -1;
            }
        }
        return append_char(buffer, capacity, used, '}');
    default:
        return -1;
    }
}

int plc_json_write(const PlcJsonValue *value, char *buffer, size_t capacity)
{
    size_t used = 0u;

    if (buffer == NULL || capacity == 0u) {
        return -1;
    }
    if (write_value(value, buffer, capacity, &used) != 0) {
        return -1;
    }
    if (used + 1u > capacity) {
        return -1;
    }
    buffer[used] = '\0';
    return (int)used;
}

/* ---------- accessors ---------- */

PlcJsonValue *plc_json_object_get(const PlcJsonValue *object, const char *key)
{
    size_t i;

    if (object == NULL || object->type != PLC_JSON_OBJECT || key == NULL) {
        return NULL;
    }
    for (i = 0; i < object->u.object.count; ++i) {
        if (strcmp(object->u.object.keys[i], key) == 0) {
            return object->u.object.values[i];
        }
    }
    return NULL;
}

const char *plc_json_get_string(const PlcJsonValue *value)
{
    if (value == NULL || value->type != PLC_JSON_STRING) {
        return NULL;
    }
    return value->u.string;
}

double plc_json_get_number(const PlcJsonValue *value)
{
    if (value == NULL || value->type != PLC_JSON_NUMBER) {
        return 0.0;
    }
    return value->u.number;
}

int plc_json_get_bool(const PlcJsonValue *value)
{
    if (value == NULL || value->type != PLC_JSON_BOOL) {
        return 0;
    }
    return value->u.boolean != 0;
}

size_t plc_json_array_size(const PlcJsonValue *value)
{
    if (value == NULL || value->type != PLC_JSON_ARRAY) {
        return 0u;
    }
    return value->u.array.count;
}

PlcJsonValue *plc_json_array_at(const PlcJsonValue *value, size_t index)
{
    if (value == NULL || value->type != PLC_JSON_ARRAY) {
        return NULL;
    }
    if (index >= value->u.array.count) {
        return NULL;
    }
    return value->u.array.items[index];
}
