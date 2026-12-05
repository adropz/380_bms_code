/*
 * bms_app.h
 *
 *  Created on: 2026年11月24日
 *      Author: shaoj
 */

#ifndef INC_BMS_APP_H_
#define INC_BMS_APP_H_

#include "main.h"
#include <stdint.h>
#include <stdbool.h>

/* ============================================================================
 * COMPILE-TIME MODE SWITCH
 * ============================================================================
 * 0 = LIVE HARDWARE MODE (default & safe):
 *     Communicates with the real BQ76952 over PC5/PC7, monitors PC9 (ALERT),
 *     updates the ST7789 LCD, and transmits real pack telemetry over FDCAN1.
 *
 * 1 = OFFLINE SIMULATION MODE (bench bring-up only):
 *     Skips I2C communication with the BQ76952 and feeds synthetic 4S cell,
 *     current, balancing, and COV fault data into the LCD and CAN bus.
 *     Use this temporarily when testing the LCD and SH-C30A USB-CAN adapter
 *     before connecting a cell simulator or battery pack.
 * ============================================================================ */
#define BMS_SIMULATION_MODE         0U

/* Main polling, LCD refresh, and CAN telemetry period (200 ms = 5 Hz) */
#define BMS_LOOP_PERIOD_MS          200U

/* How often to try re-initializing the BQ76952 if it is offline (2 seconds) */
#define BMS_REINIT_PERIOD_MS        2000U

/* Number of consecutive I2C read failures before declaring BQ76952 offline */
#define BMS_MAX_CONSEC_I2C_ERRS     5U

/* High-level BMS operating states */
typedef enum {
    BMS_STATE_OFFLINE = 0,  /* BQ76952 did not ACK or lost I2C communication */
    BMS_STATE_NORMAL,       /* BQ76952 online, zero active safety faults */
    BMS_STATE_FAULT,        /* BQ76952 online, >=1 fault bit set in Safety_Status_A */
    BMS_STATE_SIMULATION    /* Running synthetic test data (BMS_SIMULATION_MODE == 1) */
} BMS_State_t;

/* Call once during startup inside USER CODE BEGIN 2 */
void BMS_App_Init(I2C_HandleTypeDef *hi2c_bms,
                  SPI_HandleTypeDef *hspi_lcd,
                  FDCAN_HandleTypeDef *hfdcan);

/* Call continuously inside the main while(1) loop (non-blocking) */
void BMS_App_Tick(void);

/* Helper to inspect the current state in the STM32CubeIDE Live Expressions debugger */
BMS_State_t BMS_App_GetState(void);

#endif /* INC_BMS_APP_H_ */
