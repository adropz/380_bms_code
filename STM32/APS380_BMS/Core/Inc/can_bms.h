/*
 * can_bms.h
 *
 *  Created on: 2026年11月24日
 *      Author: shaoj
 */

#ifndef INC_CAN_BMS_H_
#define INC_CAN_BMS_H_

#include "main.h"
#include "bq76952.h"
#include "bms_soc.h"
#include <stdint.h>
#include <stdbool.h>

/* Standard 11-bit CAN IDs */
#define CAN_ID_CELL_VOLTAGES    0x100U
#define CAN_ID_PACK_STATUS      0x101U
#define CAN_ID_SOC_TEMPS        0x102U

bool CAN_BMS_Init(FDCAN_HandleTypeDef *hfdcan);
bool CAN_BMS_SendTelemetry(const BQ76952_Data_t *data, const BMS_Soc_t *soc);

#endif /* INC_CAN_BMS_H_ */
