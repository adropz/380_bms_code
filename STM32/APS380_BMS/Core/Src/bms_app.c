/*
 * bms_app.c
 *
 *  Created on: 2026年11月24日
 *      Author: shaoj
 */


#include "bms_app.h"
#include "soft_i2c.h"
#include "bq76952.h"
#include "st7789.h"
#include "bms_ui.h"
#include "can_bms.h"
#include <string.h>

/* --- Private Module State --- */

/* Latest snapshot of voltages, current, temperature, FETs, faults, and balancing */
static BQ76952_Data_t s_bms_data;

/* Current high-level operating state of the firmware */
static BMS_State_t    s_state          = BMS_STATE_OFFLINE;

/* Timestamp (in ms from HAL_GetTick) of the last 200 ms periodic update */
static uint32_t       s_last_loop_ms   = 0U;

#if (BMS_SIMULATION_MODE == 0U)
/* Tracks consecutive I2C errors so a single transient glitch does not trip OFFLINE */
static uint8_t        s_i2c_err_count  = 0U;

/* Timestamp of the last BQ76952 reconnect attempt while in BMS_STATE_OFFLINE */
static uint32_t       s_last_reinit_ms = 0U;

/* Previous logic level of PC9 (BMS_ALERT) used to detect rising edges */
static bool           s_prev_alert_hi  = false;
#endif

/* ============================================================================
 * SIMULATION DATA GENERATOR (Compiled only when BMS_SIMULATION_MODE == 1)
 * ============================================================================ */
#if (BMS_SIMULATION_MODE == 1U)

/*
 * Builds a repeating 12-second synthetic test sequence:
 *   - Seconds 0..8 : Normal 4S pack discharging at -1.25 A with Cell 4 balancing
 *   - Seconds 9..11: Simulated Cell 4 Over-Voltage (4.235 V) -> COV fault, CHG FET off
 * This lets you verify both normal and fault displays on the LCD and CAN monitor.
 */
static void bms_fill_simulated_data(uint32_t now_ms, BQ76952_Data_t *out) {
    uint32_t cycle_sec = (now_ms / 1000U) % 12U;
    uint16_t ripple_mv = (uint16_t)((now_ms / 200U) % 20U); /* Gentle 0..19 mV movement */

    out->device_id = BQ76952_EXPECTED_DEV_ID;

    if (cycle_sec < 9U) {
        /* Phase A: Normal discharging with slight cell imbalance (Cell 4 highest) */
        out->cell_mv[0]      = (uint16_t)(3850U + ripple_mv);
        out->cell_mv[1]      = (uint16_t)(3865U + ripple_mv);
        out->cell_mv[2]      = (uint16_t)(3840U + ripple_mv);
        out->cell_mv[3]      = (uint16_t)(3900U + ripple_mv);
        out->current_ma      = -1250; /* -1.25 A discharge */
        out->temp_deci_c     = 274;   /* 27.4 C */
        out->temp_c          = 27;
        out->fet_status      = (uint8_t)(BQ_FET_CHG_MASK | BQ_FET_DSG_MASK); /* Both ON */
        out->safety_status_a = 0x00U; /* No faults */
        out->bal_mask        = (uint8_t)(1U << 3); /* Cell 4 actively balancing */
    } else {
        /* Phase B: Simulated COV fault (> 4.20 V on Cell 4) */
        out->cell_mv[0]      = 4150U;
        out->cell_mv[1]      = 4160U;
        out->cell_mv[2]      = 4145U;
        out->cell_mv[3]      = 4235U; /* Exceeds 4.200 V COV threshold */
        out->current_ma      = 0;     /* Charging halted */
        out->temp_deci_c     = 312;   /* 31.2 C */
        out->temp_c          = 31;
        out->fet_status      = BQ_FET_DSG_MASK;   /* CHG FET opened, DSG FET still ON */
        out->safety_status_a = BQ_FAULT_COV_MASK; /* COV fault flag set */
        out->bal_mask        = (uint8_t)(1U << 3);
    }

    /* Compute stack voltage in 10 mV units to match BQ76952 register 0x34 format */
    uint32_t sum_mv = (uint32_t)out->cell_mv[0] +
                      (uint32_t)out->cell_mv[1] +
                      (uint32_t)out->cell_mv[2] +
                      (uint32_t)out->cell_mv[3];
    out->stack_10mv = (uint16_t)(sum_mv / 10U);
}

#endif /* BMS_SIMULATION_MODE == 1U */

/* ============================================================================
 * LIVE HARDWARE POLLING HELPERS (Compiled only when BMS_SIMULATION_MODE == 0)
 * ============================================================================ */
#if (BMS_SIMULATION_MODE == 0U)

/*
 * Reads the PC9 (BMS_ALERT) GPIO pin and returns true ONLY on a rising edge
 * (LOW -> HIGH transition). This triggers an immediate BQ76952 status poll
 * when a new fault occurs, without spamming I2C if ALERT stays latched HIGH.
 */
static bool bms_alert_rising_edge(void) {
    bool alert_hi = (HAL_GPIO_ReadPin(BMS_ALERT_GPIO_Port, BMS_ALERT_Pin) == GPIO_PIN_SET);
    bool triggered = (alert_hi && !s_prev_alert_hi);
    s_prev_alert_hi = alert_hi;
    return triggered;
}

/*
 * Attempts to read all live measurements from the BQ76952 and updates the
 * application state (NORMAL, FAULT, or OFFLINE after repeated I2C errors).
 */
static void bms_poll_hardware(uint32_t now_ms) {
    if (s_state == BMS_STATE_OFFLINE) {
        /* Try re-initializing the BQ76952 once every BMS_REINIT_PERIOD_MS */
        if ((now_ms - s_last_reinit_ms) >= BMS_REINIT_PERIOD_MS) {
            s_last_reinit_ms = now_ms;
            if (BQ76952_Init4S()) {
                s_i2c_err_count = 0U;
                s_state = BMS_STATE_NORMAL;
            }
        }
        return;
    }

    /* Read cell voltages, stack voltage, current, temp, FETs, faults, balancing */
    if (BQ76952_ReadAll(&s_bms_data)) {
        /* Successful read: reset error streak and evaluate fault status */
        s_i2c_err_count = 0U;
        if (s_bms_data.safety_status_a != 0U) {
            s_state = BMS_STATE_FAULT;
        } else {
            s_state = BMS_STATE_NORMAL;
        }
    } else {
        /* I2C transaction failed: attempt bus recovery and count consecutive errors */
        SoftI2C_RecoverBus();
        s_i2c_err_count++;

        if (s_i2c_err_count >= BMS_MAX_CONSEC_I2C_ERRS) {
            /* Clear stale measurements so the UI/CAN never display old voltages */
            memset(&s_bms_data, 0, sizeof(s_bms_data));
            s_state = BMS_STATE_OFFLINE;
            s_last_reinit_ms = now_ms;
        }
    }
}

#endif /* BMS_SIMULATION_MODE == 0U */

/* ============================================================================
 * PUBLIC API
 * ============================================================================ */

void BMS_App_Init(TIM_HandleTypeDef *htim_us,
                  SPI_HandleTypeDef *hspi_lcd,
                  FDCAN_HandleTypeDef *hfdcan) {
    /* Start with a zeroed telemetry struct so no garbage values appear at boot */
    memset(&s_bms_data, 0, sizeof(s_bms_data));

    /* 1. Start 1 MHz TIM6 microsecond timer and release PC5/PC7 open-drain lines */
    SoftI2C_Init(htim_us);

    /* 2. Initialize 2-inch ST7789 IPS LCD over SPI1 and draw static dashboard frame */
    ST7789_Init(hspi_lcd);
    BMS_UI_Init();

    /* 3. Start FDCAN1 in 500 kbps Classic CAN mode (SN65HVD230 transceiver on PA11/PA12) */
    (void)CAN_BMS_Init(hfdcan);

    /* 4. Initialize BMS backend (either live BQ76952 or offline simulator) */
#if (BMS_SIMULATION_MODE == 1U)
    s_state = BMS_STATE_SIMULATION;
    bms_fill_simulated_data(HAL_GetTick(), &s_bms_data);
    BMS_UI_Update(&s_bms_data, false, true);
#else
    if (BQ76952_Init4S()) {
        s_state = BMS_STATE_NORMAL;
        (void)BQ76952_ReadAll(&s_bms_data);
        if (s_bms_data.safety_status_a != 0U) {
            s_state = BMS_STATE_FAULT;
        }
    } else {
        /* Board still boots cleanly into OFFLINE state so LCD/CAN remain visible */
        s_state = BMS_STATE_OFFLINE;
        s_last_reinit_ms = HAL_GetTick();
    }
    BMS_UI_Update(&s_bms_data, (s_state != BMS_STATE_OFFLINE), false);
#endif

    s_last_loop_ms = HAL_GetTick();
}

void BMS_App_Tick(void) {
    uint32_t now_ms = HAL_GetTick();
    bool run_update = false;

    /* Run on the regular 200 ms (5 Hz) heartbeat */
    if ((now_ms - s_last_loop_ms) >= BMS_LOOP_PERIOD_MS) {
        s_last_loop_ms = now_ms;
        run_update = true;
    }

#if (BMS_SIMULATION_MODE == 0U)
    /* Also run immediately if the BQ76952 just asserted its ALERT pin (PC9) */
    if ((s_state != BMS_STATE_OFFLINE) && bms_alert_rising_edge()) {
        s_last_loop_ms = now_ms;
        run_update = true;
    }
#endif

    if (!run_update) {
        return;
    }

    /* Update data, refresh the LCD dashboard, and broadcast CAN frames 0x100 & 0x101 */
#if (BMS_SIMULATION_MODE == 1U)
    bms_fill_simulated_data(now_ms, &s_bms_data);
    BMS_UI_Update(&s_bms_data, false, true);
    (void)CAN_BMS_SendTelemetry(&s_bms_data);
#else
    bms_poll_hardware(now_ms);
    bool bms_online = (s_state != BMS_STATE_OFFLINE);
    BMS_UI_Update(&s_bms_data, bms_online, false);

    /* Only broadcast CAN frames when we have valid readings from the BQ76952 */
    if (bms_online) {
        (void)CAN_BMS_SendTelemetry(&s_bms_data);
    }
#endif
}

BMS_State_t BMS_App_GetState(void) {
    return s_state;
}
