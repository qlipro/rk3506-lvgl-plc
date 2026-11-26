#ifndef PLC_RUNTIME_H
#define PLC_RUNTIME_H

#include "plc.h"
#include "plc_io_hw.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Default scan period; the plan freezes 20 ms, configurable 10～50 ms. */
#define PLC_SCAN_DEFAULT_MS 20u

/* Command queue depth. Commands are start/stop only; compilation happens in
 * the UI thread so errors can be reported immediately. */
#define PLC_CMD_QUEUE_DEPTH 8

typedef struct {
    uint64_t scan_count;
    uint64_t overrun_count;
    uint32_t last_period_ms;
    uint32_t max_period_ms;
    uint32_t last_exec_us;
    uint32_t max_exec_us;
} PlcScanStats;

/* Published timer state. The live PlcTimerState holds a monotonic timestamp
 * that is meaningless to the UI thread; the snapshot carries only the values
 * a monitor needs, with `et_ms` clamped to `preset_ms`. */
typedef struct {
    uint32_t preset_ms;
    uint32_t et_ms; /* elapsed since the timer started, clamped to preset */
    uint8_t started;
    uint8_t done;
} PlcTimerSnapshot;

/* Double-buffered monitor snapshot. The scan thread fills one buffer and
 * swaps it in; the UI thread only ever reads a completed snapshot and never
 * touches the live PlcMemory. */
typedef struct {
    uint8_t x[PLC_X_COUNT];
    uint8_t y[PLC_Y_COUNT];
    uint8_t m[PLC_M_COUNT];
    uint8_t t[PLC_T_COUNT];
    PlcTimerSnapshot timers[PLC_T_COUNT];
    uint64_t scan_count;
    uint8_t running;
    uint8_t fault;
    PlcDiagnostic fault_diag;
} PlcSnapshot;

typedef enum {
    PLC_CMD_NONE = 0,
    PLC_CMD_START,
    PLC_CMD_STOP
} PlcCommand;

typedef struct PlcService PlcService;

/* Create a service. scan_ms == 0 selects PLC_SCAN_DEFAULT_MS. The scan
 * thread is not started until plc_service_start_thread(). */
PlcService *plc_service_create(uint32_t scan_ms);
void plc_service_destroy(PlcService *service);

PlcStatus plc_service_start_thread(PlcService *service);
PlcStatus plc_service_stop_thread(PlcService *service);

/* Queue a compiled program. It is installed on the next PLC_CMD_START. */
PlcStatus plc_service_set_program(PlcService *service,
                                  const PlcProgram *program);

/* Enqueue a command for the scan thread. Safe to call from the UI thread. */
PlcStatus plc_service_command(PlcService *service, PlcCommand command);

/* Publish the input image (X bits) for the next scan. */
void plc_service_set_inputs(PlcService *service, const uint8_t *x,
                            size_t count);

/*
 * Bind real GPIO I/O. The scan thread then reads the mapped X pins into the
 * input image and writes the mapped Y pins after each scan; STOP, a fault and
 * thread shutdown drive every mapped output low first.
 *
 * The service copies the map and the driver struct, but not whatever `ctx`
 * points to: the caller keeps the driver context alive until it calls
 * plc_service_clear_io() and destroys it.
 */
PlcStatus plc_service_set_io(PlcService *service, const PlcIoMap *map,
                             const PlcIoDriver *driver);

/* Drive mapped outputs low and stop using the driver. */
void plc_service_clear_io(PlcService *service);

/* Copy the latest snapshot. Safe to call from the UI thread. */
void plc_service_get_snapshot(PlcService *service, PlcSnapshot *out);
void plc_service_get_stats(PlcService *service, PlcScanStats *out);

#ifdef __cplusplus
}
#endif

#endif
