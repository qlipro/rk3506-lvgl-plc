#include "plc_io_rmio.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/mman.h>
#include <sys/types.h>

#define PINMUX_SELECT_PATH \
    "/sys/kernel/debug/pinctrl/pinctrl-rockchip-pinctrl/pinmux-select"

/*
 * RM_IO crossbar, read-only view. One word per pin at 0x80 + pin * 4;
 * the low 7 bits hold the function ID and 0 means plain GPIO. Reading the
 * crossbar is the only reliable "is this pad free" test on this board: the
 * function name in the pin table is just the EVB default, not what the
 * crossbar currently holds.
 */
#define RMIO_PAGE_BASE 0xff910000UL
#define RMIO_PAGE_SIZE 0x1000
#define RMIO_WORD_BASE 0x80u
#define RMIO_FUNC_MASK 0x7fu

static int rmio_fd = -1;
static volatile unsigned *rmio_map;
static int rmio_failed;

static int rmio_open(void)
{
    void *map;

    if (rmio_map != NULL) {
        return 0;
    }
    if (rmio_failed) {
        return -1;
    }
    rmio_fd = open("/dev/mem", O_RDONLY | O_SYNC);
    if (rmio_fd < 0) {
        rmio_failed = 1;
        return -1;
    }
    map = mmap(NULL, RMIO_PAGE_SIZE, PROT_READ, MAP_SHARED, rmio_fd,
               (off_t)RMIO_PAGE_BASE);
    if (map == MAP_FAILED) {
        close(rmio_fd);
        rmio_fd = -1;
        rmio_failed = 1;
        return -1;
    }
    rmio_map = (volatile unsigned *)map;
    return 0;
}

int plc_io_rmio_pin_func(int pin)
{
    const PlcIoPinDef *def;

    if (pin < 0) {
        return -1;
    }
    def = plc_io_pin_at(pin);
    if (def == NULL || !def->is_rm_io) {
        return -1;
    }
    if (rmio_open() != 0) {
        return -1;
    }
    return (int)(rmio_map[(RMIO_WORD_BASE + (unsigned)def->rm_io * 4u) / 4u] &
                 RMIO_FUNC_MASK);
}

int plc_io_rmio_pin_is_free(int pin)
{
    int func = plc_io_rmio_pin_func(pin);

    /* Unknown (no /dev/mem access) is reported as "not free" so the UI keeps
     * showing the default mux rather than claiming a pin nobody verified. */
    return func == 0 ? 1 : 0;
}

/* "PWM0_CH1" -> "pwm0-ch1", matching the DT group name suffix. */
static void function_suffix(const char *name, char *out, size_t capacity)
{
    size_t i;

    for (i = 0; name[i] != '\0' && i + 1u < capacity; ++i) {
        char c = name[i];

        if (c >= 'A' && c <= 'Z') {
            c = (char)(c - 'A' + 'a');
        } else if (c == '_') {
            c = '-';
        }
        out[i] = c;
    }
    out[i] = '\0';
}

static int select_group(const char *group, const char *function)
{
    char buffer[128];
    int fd;
    int length;
    ssize_t written;

    fd = open(PINMUX_SELECT_PATH, O_WRONLY);
    if (fd < 0) {
        return -1;
    }
    length = snprintf(buffer, sizeof(buffer), "%s %s\n", group, function);
    if (length < 0 || (size_t)length >= sizeof(buffer)) {
        close(fd);
        return -1;
    }
    written = write(fd, buffer, (size_t)length);
    close(fd);
    return written == (ssize_t)length ? 0 : -1;
}

int plc_io_rmio_apply(const PlcIoMap *map)
{
    int result = 0;
    int i;

    if (map == NULL) {
        return -1;
    }
    for (i = 0; i < (int)PLC_IO_SLOT_COUNT; ++i) {
        const PlcIoAssignment *assign = &map->slots[i];
        const PlcIoPinDef *def;
        const PlcIoFunctionDef *fn;
        char suffix[32];
        char group[64];
        char function[16];

        if (assign->kind == PLC_IO_KIND_NONE || assign->pin < 0) {
            continue;
        }
        def = plc_io_pin_at(assign->pin);
        fn = plc_io_function_at(assign->func);
        if (def == NULL || fn == NULL || !def->is_rm_io) {
            continue;
        }
        if (fn->function_id == PLC_IO_FUNC_ID_GPIO) {
            continue; /* the pad drives without routing */
        }
        function_suffix(fn->name, suffix, sizeof(suffix));
        (void)snprintf(group, sizeof(group), "rm-io%u-%s",
                       (unsigned)def->rm_io, suffix);
        (void)snprintf(function, sizeof(function), "rm_io%u",
                       (unsigned)def->rm_io);
        if (select_group(group, function) != 0) {
            result = -1;
        }
    }
    return result;
}
