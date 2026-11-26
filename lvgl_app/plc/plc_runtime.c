#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE 1
#endif

#include "plc_runtime.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/*
 * Scan-thread service.
 *
 * The relay kernel (plc_il.c / plc_vm.c) stays free of threads. This file is
 * the platform layer that owns the scan thread, the command queue, the live
 * memory/runtime and the double-buffered monitor snapshot.
 *
 * Thread rules:
 *   - the scan thread never calls LVGL, does file I/O, printf or blocking
 *     serial; it only runs plc_scan() and publishes a snapshot;
 *   - the UI thread never touches live memory; it reads a snapshot copy and
 *     writes inputs/commands under the service lock;
 *   - the lock is only held for short, non-blocking sections.
 */

struct PlcService {
    uint32_t scan_ms;
    uint64_t period_ns;

    PlcProgram program;
    PlcProgram program_next;
    int program_pending;

    PlcMemory memory;
    PlcRuntime runtime;

    uint8_t input_x[PLC_X_COUNT];

    PlcCommand cmd_queue[PLC_CMD_QUEUE_DEPTH];
    int cmd_head;
    int cmd_tail;
    int cmd_count;

    PlcSnapshot snapshot[2];
    int snapshot_write;
    int snapshot_read;

    PlcScanStats stats;
    PlcDiagnostic fault_diag;
    uint64_t next_deadline_ns;
    uint64_t last_scan_ms;

    /* Bound GPIO I/O, valid only while io_valid is set. */
    int io_valid;
    PlcIoMap io_map;
    PlcIoDriver io_driver;

    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t cond;
    int thread_started;
    int thread_stop;
    int running;
    int fault;
};

static void *scan_thread_main(void *arg);

static uint64_t monotonic_ns(void)
{
    struct timespec ts;

    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static uint64_t monotonic_ms(void)
{
    return monotonic_ns() / 1000000ULL;
}

static void fill_snapshot(PlcService *service, PlcSnapshot *snap)
{
    size_t i;

    memcpy(snap->x, service->memory.x, sizeof(snap->x));
    memcpy(snap->y, service->memory.y, sizeof(snap->y));
    memcpy(snap->m, service->memory.m, sizeof(snap->m));
    memcpy(snap->t, service->memory.t, sizeof(snap->t));

    /* Timers only mean something while the program scans. Outside RUN the
     * scan thread no longer advances them, so publish a stopped timer instead
     * of a frozen countdown. */
    for (i = 0; i < PLC_T_COUNT; ++i) {
        const PlcTimerState *live = &service->runtime.timers[i];
        PlcTimerSnapshot *out = &snap->timers[i];

        if (!service->running) {
            out->preset_ms = 0u;
            out->et_ms = 0u;
            out->started = 0u;
            out->done = 0u;
            continue;
        }
        out->preset_ms = live->preset_ms;
        out->et_ms = live->accumulated_ms;
        if (live->preset_ms != 0u && out->et_ms > live->preset_ms) {
            out->et_ms = live->preset_ms;
        }
        out->started = live->started != 0u ? 1u : 0u;
        out->done = live->done != 0u ? 1u : 0u;
    }

    snap->scan_count = service->stats.scan_count;
    snap->running = service->running != 0 ? 1u : 0u;
    snap->fault = service->fault != 0 ? 1u : 0u;
    snap->fault_diag = service->fault_diag;
}

static void clear_fault(PlcService *service)
{
    service->fault = 0;
    service->fault_diag.status = PLC_OK;
    service->fault_diag.line = 0;
    service->fault_diag.message[0] = '\0';
}

/* Stop on an I/O failure with a readable reason. */
static void service_fault(PlcService *service, const char *message)
{
    service->running = 0;
    service->fault = 1;
    service->fault_diag.status = PLC_ERR_LOGIC;
    service->fault_diag.line = 0;
    (void)snprintf(service->fault_diag.message,
                   sizeof(service->fault_diag.message), "%s", message);
}

/* Drive every mapped output physically low; no-op without bound I/O. */
static void service_safe_off(PlcService *service)
{
    if (service->io_valid) {
        (void)plc_io_hw_safe_off(&service->io_map, &service->io_driver);
    }
}

PlcService *plc_service_create(uint32_t scan_ms)
{
    PlcService *service;
    pthread_condattr_t cond_attr;

    service = (PlcService *)calloc(1, sizeof(*service));
    if (service == NULL) {
        return NULL;
    }
    if (scan_ms == 0u) {
        scan_ms = PLC_SCAN_DEFAULT_MS;
    }
    service->scan_ms = scan_ms;
    service->period_ns = (uint64_t)scan_ms * 1000000ULL;
    service->snapshot_write = 0;
    service->snapshot_read = 0;

    if (pthread_mutex_init(&service->lock, NULL) != 0) {
        free(service);
        return NULL;
    }
    /* Use CLOCK_MONOTONIC for the deadline wait so the scan period does not
     * drift with wall-clock adjustments. */
    if (pthread_condattr_init(&cond_attr) != 0 ||
        pthread_condattr_setclock(&cond_attr, CLOCK_MONOTONIC) != 0 ||
        pthread_cond_init(&service->cond, &cond_attr) != 0) {
        pthread_mutex_destroy(&service->lock);
        free(service);
        return NULL;
    }
    pthread_condattr_destroy(&cond_attr);

    return service;
}

void plc_service_destroy(PlcService *service)
{
    if (service == NULL) {
        return;
    }
    (void)plc_service_stop_thread(service);
    pthread_mutex_destroy(&service->lock);
    pthread_cond_destroy(&service->cond);
    free(service);
}

PlcStatus plc_service_start_thread(PlcService *service)
{
    if (service == NULL) {
        return PLC_ERR_ARGUMENT;
    }
    if (service->thread_started) {
        return PLC_OK;
    }
    service->thread_stop = 0;
    if (pthread_create(&service->thread, NULL, scan_thread_main,
                       service) != 0) {
        service->thread_started = 0;
        return PLC_ERR_LOGIC;
    }
    service->thread_started = 1;
    return PLC_OK;
}

PlcStatus plc_service_stop_thread(PlcService *service)
{
    if (service == NULL) {
        return PLC_ERR_ARGUMENT;
    }
    if (!service->thread_started) {
        return PLC_OK;
    }
    pthread_mutex_lock(&service->lock);
    service->thread_stop = 1;
    pthread_cond_broadcast(&service->cond);
    pthread_mutex_unlock(&service->lock);
    pthread_join(service->thread, NULL);
    service->thread_started = 0;
    return PLC_OK;
}

PlcStatus plc_service_set_program(PlcService *service,
                                  const PlcProgram *program)
{
    if (service == NULL || program == NULL) {
        return PLC_ERR_ARGUMENT;
    }
    pthread_mutex_lock(&service->lock);
    service->program_next = *program;
    service->program_pending = 1;
    pthread_mutex_unlock(&service->lock);
    return PLC_OK;
}

PlcStatus plc_service_command(PlcService *service, PlcCommand command)
{
    if (service == NULL) {
        return PLC_ERR_ARGUMENT;
    }
    if (command != PLC_CMD_START && command != PLC_CMD_STOP) {
        return PLC_ERR_ARGUMENT;
    }
    pthread_mutex_lock(&service->lock);
    if (service->cmd_count < PLC_CMD_QUEUE_DEPTH) {
        service->cmd_queue[service->cmd_tail] = command;
        service->cmd_tail =
            (service->cmd_tail + 1) % PLC_CMD_QUEUE_DEPTH;
        service->cmd_count++;
        pthread_cond_signal(&service->cond);
    }
    pthread_mutex_unlock(&service->lock);
    return PLC_OK;
}

void plc_service_set_inputs(PlcService *service, const uint8_t *x,
                            size_t count)
{
    size_t n;

    if (service == NULL || x == NULL) {
        return;
    }
    n = count < PLC_X_COUNT ? count : PLC_X_COUNT;
    pthread_mutex_lock(&service->lock);
    memcpy(service->input_x, x, n);
    pthread_mutex_unlock(&service->lock);
}

PlcStatus plc_service_set_io(PlcService *service, const PlcIoMap *map,
                             const PlcIoDriver *driver)
{
    if (service == NULL || map == NULL || driver == NULL) {
        return PLC_ERR_ARGUMENT;
    }
    if (driver->read_line == NULL || driver->write_line == NULL) {
        return PLC_ERR_ARGUMENT;
    }
    pthread_mutex_lock(&service->lock);
    service->io_map = *map;
    service->io_driver = *driver;
    service->io_valid = 1;
    pthread_mutex_unlock(&service->lock);
    return PLC_OK;
}

void plc_service_clear_io(PlcService *service)
{
    if (service == NULL) {
        return;
    }
    pthread_mutex_lock(&service->lock);
    service_safe_off(service);
    service->io_valid = 0;
    service->io_driver.read_line = NULL;
    service->io_driver.write_line = NULL;
    service->io_driver.ctx = NULL;
    pthread_mutex_unlock(&service->lock);
}

void plc_service_get_snapshot(PlcService *service, PlcSnapshot *out)
{
    if (service == NULL || out == NULL) {
        return;
    }
    pthread_mutex_lock(&service->lock);
    *out = service->snapshot[service->snapshot_read];
    pthread_mutex_unlock(&service->lock);
}

void plc_service_get_stats(PlcService *service, PlcScanStats *out)
{
    if (service == NULL || out == NULL) {
        return;
    }
    pthread_mutex_lock(&service->lock);
    *out = service->stats;
    pthread_mutex_unlock(&service->lock);
}

static void *scan_thread_main(void *arg)
{
    PlcService *service = (PlcService *)arg;

    for (;;) {
        PlcDiagnostic diag;
        uint64_t now_ns;
        uint64_t now_ms;

        pthread_mutex_lock(&service->lock);

        if (service->thread_stop) {
            service_safe_off(service);
            pthread_mutex_unlock(&service->lock);
            break;
        }

        /* Apply queued commands. */
        while (service->cmd_count > 0) {
            PlcCommand command = service->cmd_queue[service->cmd_head];

            service->cmd_head =
                (service->cmd_head + 1) % PLC_CMD_QUEUE_DEPTH;
            service->cmd_count--;

            if (command == PLC_CMD_START) {
                if (service->program_pending) {
                    service->program = service->program_next;
                    service->program_pending = 0;
                }
                plc_memory_init(&service->memory);
                plc_runtime_init(&service->runtime);
                service->running = 1;
                clear_fault(service);
                service->stats.scan_count = 0;
                service->stats.last_period_ms = 0;
                service->stats.max_period_ms = 0;
                service->last_scan_ms = 0;
                service->next_deadline_ns = 0;
            } else if (command == PLC_CMD_STOP) {
                service->running = 0;
                service_safe_off(service);
                plc_memory_init(&service->memory);
                clear_fault(service);
                service->stats.scan_count = 0;
                service->stats.last_period_ms = 0;
                service->stats.max_period_ms = 0;
                service->last_scan_ms = 0;
            }
        }

        now_ns = monotonic_ns();
        if (service->next_deadline_ns == 0u) {
            service->next_deadline_ns = now_ns + service->period_ns;
        }

        if (service->running) {
            uint64_t exec_start_ns;
            uint64_t exec_end_ns;
            uint32_t exec_us;
            PlcStatus status;
            int io_ok = 1;

            /* Commit the input image, then let bound hardware override the
             * mapped X bits; unmapped bits keep the UI's SIM value. */
            memcpy(service->memory.x, service->input_x,
                   sizeof(service->memory.x));
            if (service->io_valid &&
                plc_io_hw_read_inputs(&service->io_map, &service->io_driver,
                                      service->memory.x, PLC_X_COUNT) != 0) {
                io_ok = 0;
            }

            if (!io_ok) {
                service_fault(service, "GPIO input read failed");
                service_safe_off(service);
                plc_memory_init(&service->memory);
            } else {
                now_ms = monotonic_ms();
                exec_start_ns = monotonic_ns();
                status = plc_scan(&service->program, &service->memory,
                                  &service->runtime, now_ms, &diag);
                exec_end_ns = monotonic_ns();

                if (status != PLC_OK) {
                    service->running = 0;
                    service->fault = 1;
                    service->fault_diag = diag;
                    /* Safe state: outputs low, then clear the image. */
                    service_safe_off(service);
                    plc_memory_init(&service->memory);
                } else {
                    service->stats.scan_count++;
                    exec_us =
                        (uint32_t)((exec_end_ns - exec_start_ns) / 1000ULL);
                    service->stats.last_exec_us = exec_us;
                    if (exec_us > service->stats.max_exec_us) {
                        service->stats.max_exec_us = exec_us;
                    }
                    if (service->last_scan_ms != 0u) {
                        uint64_t period = now_ms - service->last_scan_ms;

                        service->stats.last_period_ms = (uint32_t)period;
                        if (period > service->stats.max_period_ms) {
                            service->stats.max_period_ms = (uint32_t)period;
                        }
                    }
                    service->last_scan_ms = now_ms;

                    if (service->io_valid &&
                        plc_io_hw_write_outputs(&service->io_map,
                                                &service->io_driver,
                                                service->memory.y,
                                                PLC_Y_COUNT) != 0) {
                        service_fault(service, "GPIO output write failed");
                        service_safe_off(service);
                        plc_memory_init(&service->memory);
                    }
                }
            }
        }

        /* Publish the snapshot into the inactive buffer, then swap. */
        {
            PlcSnapshot *snap = &service->snapshot[service->snapshot_write];

            fill_snapshot(service, snap);
            service->snapshot_read = service->snapshot_write;
            service->snapshot_write ^= 1;
        }

        /* Wait for the next deadline, or wake early on a command. */
        now_ns = monotonic_ns();
        if (now_ns >= service->next_deadline_ns) {
            service->stats.overrun_count++;
            service->next_deadline_ns = now_ns + service->period_ns;
        }
        {
            struct timespec ts;

            ts.tv_sec = (time_t)(service->next_deadline_ns / 1000000000ULL);
            ts.tv_nsec =
                (long)(service->next_deadline_ns % 1000000000ULL);
            if (pthread_cond_timedwait(&service->cond, &service->lock, &ts) ==
                ETIMEDOUT) {
                service->next_deadline_ns += service->period_ns;
            }
        }

        pthread_mutex_unlock(&service->lock);
    }

    return NULL;
}
