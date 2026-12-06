/*
 * bms_ui.h
 *
 *  Created on: 2026年11月24日
 *      Author: shaoj
 */

//BMS Dashboard UI

//The dashboard updates in place without clearing the whole screen, keeping refresh flicker-free at 5 Hz:
//
//Top bar: Title (APS380 4S BMS) and mode/health badge (OK, SIM, OFFLINE, or FAULT).
//
//Pack summary: Stack voltage, signed current (+ charge / - discharge), hybrid SoC % + bar,
//              CHG/DSG MOSFET states, and external T1-T3 NTC + BQ76952 die temperatures.
//
//Cell rows (C1–C4): Millivolt readout, horizontal voltage bar scaled from 3.00 V to 4.20 V, and a yellow BAL indicator when passive balancing is active on that cell.
//
//Bottom status strip: Green normal bar or red fault list (COV, CUV, OCC, OCD, SCD).

#ifndef INC_BMS_UI_H_
#define INC_BMS_UI_H_

#include "bq76952.h"
#include "bms_soc.h"
#include <stdbool.h>

void BMS_UI_Init(void);
void BMS_UI_Update(const BQ76952_Data_t *data, const BMS_Soc_t *soc, bool bms_online, bool sim_mode);

#endif /* INC_BMS_UI_H_ */
