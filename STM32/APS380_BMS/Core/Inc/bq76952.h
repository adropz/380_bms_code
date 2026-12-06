#ifndef INC_BQ76952_H_
#define INC_BQ76952_H_

#include "main.h"
#include <stdint.h>
#include <stdbool.h>

/*
 * BQ76952 default 7-bit I2C address is 0x08.
 * STM32 HAL I2C functions expect the 7-bit address left-shifted by 1 bit
 * (8-bit write address format: 0x08 << 1 = 0x10).
 */
#define BQ76952_I2C_ADDR            (0x08U << 1)
#define BQ76952_EXPECTED_DEV_ID     0x7695U

/* Generous per-transaction timeout (ms) to allow BQ76952 clock stretching */
#define BQ76952_I2C_TIMEOUT_MS      100U

/* FET_Status (0x7F) bitmasks */
#define BQ_FET_CHG_MASK             (1U << 0)
#define BQ_FET_DSG_MASK             (1U << 2)

/* Safety_Status_A (0x03) bitmasks */
#define BQ_FAULT_CUV_MASK           (1U << 2)
#define BQ_FAULT_COV_MASK           (1U << 3)
#define BQ_FAULT_OCC_MASK           (1U << 4)
#define BQ_FAULT_OCD1_MASK          (1U << 5)
#define BQ_FAULT_OCD2_MASK          (1U << 6)
#define BQ_FAULT_SCD_MASK           (1U << 7)

/* Sentinel values for disconnected / invalid external thermistors */
#define BQ_TEMP_INVALID_DECI_C      ((int16_t)-32768)
#define BQ_TEMP_INVALID_C           ((int8_t)-128)

/* Valid operating range for detecting attached 103AT-2 NTCs (-30.0 C .. +150.0 C) */
#define BQ_EXT_TEMP_MIN_DECI_C      ((int16_t)-300)
#define BQ_EXT_TEMP_MAX_DECI_C      ((int16_t)1500)

/* Snapshot of all live 4S BMS measurements and status flags */
typedef struct {
    uint16_t cell_mv[4];        /* Cell 1..4 voltages in mV (VC1, VC2, VC3, VC16) */
    uint16_t stack_10mv;        /* Stack voltage in 10 mV units (e.g., 1480 = 14.80 V) */
    int16_t  current_ma;        /* Pack current in mA (+ charge, - discharge) */
    int16_t  temp_deci_c;       /* Internal die temp in 0.1 C (e.g., 254 = 25.4 C) */
    int8_t   temp_c;            /* Internal die temp in whole C (for CAN frame 0x101) */
    int16_t  ext_temp_deci_c[3];/* External NTC TS1..TS3 in 0.1 C (BQ_TEMP_INVALID_DECI_C if open) */
    int8_t   ext_temp_c[3];     /* External NTC TS1..TS3 in whole C (BQ_TEMP_INVALID_C if open) */
    uint8_t  ext_temp_valid;    /* Bitmask: bit 0 = TS1, bit 1 = TS2, bit 2 = TS3 valid */
    double   passq_mah;         /* Hardware accumulated passed charge from DASTATUS6 (mAh) */
    uint32_t passq_time_s;      /* Hardware accumulation time from DASTATUS6 (seconds) */
    bool     passq_valid;       /* True if DASTATUS6 read succeeded on this cycle */
    uint8_t  fet_status;        /* Raw 0x7F register */
    uint8_t  safety_status_a;   /* Raw 0x03 register */
    uint8_t  bal_mask;          /* Bits 0..3 = Cells 1..4 currently balancing */
    uint16_t device_id;         /* Should read 0x7695 */
} BQ76952_Data_t;

/* Pass &hi2c3 once during startup (also safe to call again when recovering from OFFLINE) */
bool BQ76952_Init4S(I2C_HandleTypeDef *hi2c);

/* Resets the STM32 I2C3 peripheral state machine if a bus error or lockup occurs */
void BQ76952_RecoverBus(void);

bool BQ76952_ReadDeviceID(uint16_t *dev_id);
bool BQ76952_ReadAll(BQ76952_Data_t *out);
bool BQ76952_ResetPassQ(void);
bool BQ76952_SetAllFetsOn(void);
bool BQ76952_SetAllFetsOff(void);

#endif /* INC_BQ76952_H_ */
