#include "bms_app.h"
#include "bq76952.h"
#include "bms_soc.h"
#include "st7789.h"
#include "bms_ui.h"
#include "can_bms.h"
#include <string.h>

/* --- Private Module State --- */

/* Latest snapshot of voltages, current, temperature, FETs, faults, and balancing */
static BQ76952_Data_t     s_bms_data;

/* Latest pack SoC estimates (hybrid BQ76952 DASTATUS6 + OCV, and MCU coulomb) */
static BMS_Soc_t          s_soc_data;

/* Current high-level operating state of the firmware */
static BMS_State_t        s_state          = BMS_STATE_OFFLINE;

/* Timestamp (in ms from HAL_GetTick) of the last 200 ms periodic update */
static uint32_t           s_last_loop_ms   = 0U;

#if (BMS_SIMULATION_MODE == 0U)
/* Stored HAL I2C3 handle so OFFLINE retries can re-initialize the BQ76952 */
static I2C_HandleTypeDef *s_hi2c_bms       = NULL;

/* Tracks consecutive I2C errors so a single transient glitch does not trip OFFLINE */
static uint8_t            s_i2c_err_count  = 0U;

/* Timestamp of the last BQ76952 reconnect attempt while in BMS_STATE_OFFLINE */
static uint32_t           s_last_reinit_ms = 0U;

/* Previous logic level of PC10 (BMS_ALERT) used to detect rising edges */
static bool               s_prev_alert_hi  = false;
#endif

/* ============================================================================
 * SIMULATION DATA GENERATOR (Compiled only when BMS_SIMULATION_MODE == 1)
 * ============================================================================ */
#if (BMS_SIMULATION_MODE == 1U)

/*
 * Builds a repeating 12-second synthetic test sequence:
 *   - Seconds 0..8 : Normal 4S pack discharging at -1.25 A with Cell 4 balancing
 *   - Seconds 9..11: Simulated Cell 4 Over-Voltage (4.235 V) -> COV fault, CHG FET off
 */
static void bms_fill_simulated_data(uint32_t now_ms, BQ76952_Data_t *out) {
    uint32_t cycle_sec = (now_ms / 1000U) % 12U;
    uint16_t ripple_mv = (uint16_t)((now_ms / 200U) % 20U);

    out->device_id = BQ76952_EXPECTED_DEV_ID;

    if (cycle_sec < 9U) {
        out->cell_mv[0]         = (uint16_t)(3850U + ripple_mv);
        out->cell_mv[1]         = (uint16_t)(3865U + ripple_mv);
        out->cell_mv[2]         = (uint16_t)(3840U + ripple_mv);
        out->cell_mv[3]         = (uint16_t)(3900U + ripple_mv);
        out->current_ma         = -1250;
        out->temp_deci_c        = 274;
        out->temp_c             = 27;
        out->ext_temp_deci_c[0] = 248;
        out->ext_temp_deci_c[1] = 253;
        out->ext_temp_deci_c[2] = 269;
        out->ext_temp_c[0]      = 25;
        out->ext_temp_c[1]      = 25;
        out->ext_temp_c[2]      = 27;
        out->ext_temp_valid     = 0x07U;
        out->passq_valid        = false;
        out->fet_status         = (uint8_t)(BQ_FET_CHG_MASK | BQ_FET_DSG_MASK);
        out->safety_status_a    = 0x00U;
        out->bal_mask           = (uint8_t)(1U << 3);
    } else {
        out->cell_mv[0]         = 4150U;
        out->cell_mv[1]         = 4160U;
        out->cell_mv[2]         = 4145U;
        out->cell_mv[3]         = 4235U;
        out->current_ma         = 0;
        out->temp_deci_c        = 312;
        out->temp_c             = 31;
        out->ext_temp_deci_c[0] = 281;
        out->ext_temp_deci_c[1] = 286;
        out->ext_temp_deci_c[2] = 304;
        out->ext_temp_c[0]      = 28;
        out->ext_temp_c[1]      = 29;
        out->ext_temp_c[2]      = 30;
        out->ext_temp_valid     = 0x07U;
        out->passq_valid        = false;
        out->fet_status         = BQ_FET_DSG_MASK;
        out->safety_status_a    = BQ_FAULT_COV_MASK;
        out->bal_mask           = (uint8_t)(1U << 3);
    }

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
 * Reads PC10 (BMS_ALERT) and returns true ONLY on a rising edge (LOW -> HIGH).
 * Forces an immediate BQ76952 fault read without spamming I2C if ALERT stays HIGH.
 */
static bool bms_alert_rising_edge(void) {
    bool alert_hi  = (HAL_GPIO_ReadPin(BMS_ALERT_GPIO_Port, BMS_ALERT_Pin) == GPIO_PIN_SET);
    bool triggered = (alert_hi && !s_prev_alert_hi);
    s_prev_alert_hi = alert_hi;
    return triggered;
}

/*
 * Polls live measurements from the BQ76952 over hardware I2C3 and manages
 * NORMAL / FAULT / OFFLINE state transitions and automatic bus recovery.
 */
static void bms_poll_hardware(uint32_t now_ms) {
    if (s_state == BMS_STATE_OFFLINE) {
        if ((now_ms - s_last_reinit_ms) >= BMS_REINIT_PERIOD_MS) {
            s_last_reinit_ms = now_ms;
            if (BQ76952_Init4S(s_hi2c_bms)) {
                s_i2c_err_count = 0U;
                s_state = BMS_STATE_NORMAL;
            }
        }
        return;
    }

    if (BQ76952_ReadAll(&s_bms_data)) {
        s_i2c_err_count = 0U;
        s_state = (s_bms_data.safety_status_a != 0U) ? BMS_STATE_FAULT : BMS_STATE_NORMAL;
        BMS_SoC_Update(&s_bms_data, now_ms, &s_soc_data);
    } else {
        /* Reset the STM32 I2C3 peripheral on failure and count consecutive errors */
        BQ76952_RecoverBus();
        s_i2c_err_count++;

        if (s_i2c_err_count >= BMS_MAX_CONSEC_I2C_ERRS) {
            /* Zero stale data so neither the LCD nor CAN displays outdated readings */
            memset(&s_bms_data, 0, sizeof(s_bms_data));
            BMS_SoC_Reset();
            s_soc_data.soc_ic_deci_pct  = BMS_SOC_INVALID;
            s_soc_data.soc_mcu_deci_pct = BMS_SOC_INVALID;
            s_soc_data.valid            = false;
            s_soc_data.ocv_sync_active  = false;
            s_state = BMS_STATE_OFFLINE;
            s_last_reinit_ms = now_ms;
        }
    }
}

#endif /* BMS_SIMULATION_MODE == 0U */

/* ============================================================================
 * PUBLIC API
 * ============================================================================ */

void BMS_App_Init(I2C_HandleTypeDef *hi2c_bms,
                  SPI_HandleTypeDef *hspi_lcd,
                  FDCAN_HandleTypeDef *hfdcan) {
    memset(&s_bms_data, 0, sizeof(s_bms_data));
    BMS_SoC_Reset();
    s_soc_data.soc_ic_deci_pct  = BMS_SOC_INVALID;
    s_soc_data.soc_mcu_deci_pct = BMS_SOC_INVALID;
    s_soc_data.valid            = false;
    s_soc_data.ocv_sync_active  = false;

    /* 1. Initialize 2-inch ST7789 IPS LCD over SPI1 and draw static dashboard frame */
    ST7789_Init(hspi_lcd);
    BMS_UI_Init();

    /* 2. Start FDCAN1 in 500 kbps Classic CAN mode (SN65HVD230 on PA11/PA12) */
    (void)CAN_BMS_Init(hfdcan);

    /* 3. Initialize BMS backend (native HAL I2C3 on PC8/PC9, or simulation mode) */
    uint32_t now_ms = HAL_GetTick();
#if (BMS_SIMULATION_MODE == 1U)
    (void)hi2c_bms; /* Unused in simulation mode */
    s_state = BMS_STATE_SIMULATION;
    bms_fill_simulated_data(now_ms, &s_bms_data);
    BMS_SoC_Update(&s_bms_data, now_ms, &s_soc_data);
    BMS_UI_Update(&s_bms_data, &s_soc_data, false, true);
#else
    s_hi2c_bms = hi2c_bms;
    if (BQ76952_Init4S(s_hi2c_bms)) {
        s_state = BMS_STATE_NORMAL;
        if (BQ76952_ReadAll(&s_bms_data)) {
            BMS_SoC_Update(&s_bms_data, now_ms, &s_soc_data);
        }
        if (s_bms_data.safety_status_a != 0U) {
            s_state = BMS_STATE_FAULT;
        }
    } else {
        s_state = BMS_STATE_OFFLINE;
        s_last_reinit_ms = now_ms;
    }
    BMS_UI_Update(&s_bms_data, &s_soc_data, (s_state != BMS_STATE_OFFLINE), false);
#endif

    s_last_loop_ms = now_ms;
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
    /* Also run immediately if the BQ76952 just asserted PC10 (BMS_ALERT) */
    if ((s_state != BMS_STATE_OFFLINE) && bms_alert_rising_edge()) {
        s_last_loop_ms = now_ms;
        run_update = true;
    }
#endif

    if (!run_update) {
        return;
    }

#if (BMS_SIMULATION_MODE == 1U)
    bms_fill_simulated_data(now_ms, &s_bms_data);
    BMS_SoC_Update(&s_bms_data, now_ms, &s_soc_data);
    BMS_UI_Update(&s_bms_data, &s_soc_data, false, true);
    (void)CAN_BMS_SendTelemetry(&s_bms_data, &s_soc_data);
#else
    bms_poll_hardware(now_ms);
    bool bms_online = (s_state != BMS_STATE_OFFLINE);
    BMS_UI_Update(&s_bms_data, &s_soc_data, bms_online, false);

    if (bms_online) {
        (void)CAN_BMS_SendTelemetry(&s_bms_data, &s_soc_data);
    }
#endif
}

BMS_State_t BMS_App_GetState(void) {
    return s_state;
}
