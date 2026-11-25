#ifndef PLC_H
#define PLC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* H5U-compatible soft-element ranges used by the relay core. */
#define PLC_X_COUNT 1024u
#define PLC_Y_COUNT 1024u
#define PLC_M_COUNT 8192u
#define PLC_T_COUNT 32u
#define PLC_MAX_CODE 1024u
#define PLC_STACK_DEPTH 32u

typedef enum {
    PLC_DEV_X = 0,
    PLC_DEV_Y,
    PLC_DEV_M,
    PLC_DEV_T
} PlcDevice;

typedef struct {
    PlcDevice device;
    uint16_t address;
} PlcBitRef;

typedef enum {
    PLC_OP_LD = 0,
    PLC_OP_LDI,
    PLC_OP_AND,
    PLC_OP_ANI,
    PLC_OP_OR,
    PLC_OP_ORI,
    PLC_OP_ANB,
    PLC_OP_ORB,
    PLC_OP_OUT,
    PLC_OP_SET,
    PLC_OP_RST,
    PLC_OP_TON,
    PLC_OP_MPS,
    PLC_OP_MRD,
    PLC_OP_MPP,
    PLC_OP_NOP,
    PLC_OP_END
} PlcOp;

typedef struct {
    PlcOp op;
    PlcBitRef ref;
    uint32_t operand; /* TON preset time, in milliseconds */
    uint32_t line;
} PlcInstruction;

typedef struct {
    PlcInstruction code[PLC_MAX_CODE];
    uint16_t count;
} PlcProgram;

typedef struct {
    uint8_t x[PLC_X_COUNT];
    uint8_t y[PLC_Y_COUNT];
    uint8_t m[PLC_M_COUNT];
    uint8_t t[PLC_T_COUNT]; /* timer done bits, readable as T contacts */
} PlcMemory;

typedef struct {
    uint32_t preset_ms;
    uint32_t accumulated_ms;
    uint64_t last_ms;
    uint8_t started;
    uint8_t done;
} PlcTimerState;

typedef struct {
    uint8_t acc;
    uint8_t has_acc;
    uint8_t rung_done;
    uint8_t first_scan;
    uint8_t started;
    uint64_t start_ms;

    uint8_t block_stack[PLC_STACK_DEPTH];
    uint8_t block_sp;
    uint8_t mps_stack[PLC_STACK_DEPTH];
    uint8_t mps_sp;

    PlcTimerState timers[PLC_T_COUNT];
} PlcRuntime;

typedef enum {
    PLC_OK = 0,
    PLC_ERR_ARGUMENT,
    PLC_ERR_SYNTAX,
    PLC_ERR_OPERAND,
    PLC_ERR_ADDRESS,
    PLC_ERR_UNSUPPORTED,
    PLC_ERR_PROGRAM_FULL,
    PLC_ERR_DUPLICATE_COIL,
    PLC_ERR_STACK,
    PLC_ERR_LOGIC
} PlcStatus;

typedef struct {
    PlcStatus status;
    uint32_t line;
    char message[160];
} PlcDiagnostic;

const char *plc_status_text(PlcStatus status);

void plc_program_init(PlcProgram *program);
PlcStatus plc_program_parse(PlcProgram *program, const char *source,
                            PlcDiagnostic *diag);
PlcStatus plc_program_validate(const PlcProgram *program, PlcDiagnostic *diag);

void plc_memory_init(PlcMemory *memory);
uint8_t plc_memory_get_bit(const PlcMemory *memory, PlcDevice device,
                           uint16_t address);
void plc_memory_set_bit(PlcMemory *memory, PlcDevice device, uint16_t address,
                        uint8_t value);

void plc_runtime_init(PlcRuntime *runtime);
PlcStatus plc_scan(const PlcProgram *program, PlcMemory *memory,
                   PlcRuntime *runtime, uint64_t now_ms, PlcDiagnostic *diag);

uint32_t plc_timer_get_preset_ms(const PlcRuntime *runtime, uint16_t address);
uint32_t plc_timer_get_et_ms(const PlcRuntime *runtime, uint16_t address);

#ifdef __cplusplus
}
#endif

#endif
