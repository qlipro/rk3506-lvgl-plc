#include "plc.h"

#include <stdio.h>
#include <stdlib.h>

static char *read_file(const char *path)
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
    if (size < 0L || fseek(file, 0L, SEEK_SET) != 0) {
        fclose(file);
        return NULL;
    }
    buffer = (char *)malloc((size_t)size + 1u);
    if (buffer == NULL) {
        fclose(file);
        return NULL;
    }
    if (fread(buffer, 1u, (size_t)size, file) != (size_t)size) {
        free(buffer);
        fclose(file);
        return NULL;
    }
    buffer[size] = '\0';
    fclose(file);
    return buffer;
}

int main(int argc, char **argv)
{
    char *source;
    PlcProgram *program;
    PlcDiagnostic diag;
    PlcStatus status;

    if (argc != 2) {
        fprintf(stderr, "usage: %s <program.il>\n", argv[0]);
        return 2;
    }

    source = read_file(argv[1]);
    if (source == NULL) {
        fprintf(stderr, "cannot read %s\n", argv[1]);
        return 2;
    }
    program = (PlcProgram *)malloc(sizeof(*program));
    if (program == NULL) {
        fprintf(stderr, "out of memory\n");
        free(source);
        return 2;
    }

    status = plc_program_parse(program, source, &diag);
    if (status != PLC_OK) {
        fprintf(stderr, "%s:%u: %s: %s\n", argv[1], (unsigned)diag.line,
                plc_status_text(status), diag.message);
        free(program);
        free(source);
        return 1;
    }

    printf("OK: %u instruction(s)\n", (unsigned)program->count);
    free(program);
    free(source);
    return 0;
}
