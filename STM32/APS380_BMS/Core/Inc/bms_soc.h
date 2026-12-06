/*
 * bms_soc.h
 *
 * Hybrid Pack State-of-Charge (SoC) Estimator for 4S 3500 mAh 18650 Pack:
 *   - Primary (soc_ic):  OCV-seeded + BQ76952 hardware DASTATUS6 (PASSQ)
 *                        coulomb counting + rest OCV drift correction +
 *                        top/bottom voltage anchors.
 *   - Secondary (soc_mcu): OCV-seeded STM32 software coulomb counting (I * dt)
 *                          for side-by-side comparison in BMS_GUI_Simplified.
 */

#ifndef INC_BMS_SOC_H_
#define INC_BMS_SOC_H_

#include "bq76952.h"
#include <stdint.h>
#include <stdbool.h>

/*
 * Nominal usable pack capacity in mAh (4S1P 18650 labelled 3500 mAh, 3.7 V).
 * Tune this value after logging a full 4.20 V -> 3.00 V discharge cycle if
 * measured usable capacity down to the 3.00 V cutoff differs from 3500 mAh.
 */
#define BMS_PACK_CAPACITY_MAH       3500.0f

/* Sentinel for uninitialized / offline SoC */
#define BMS_SOC_INVALID             0xFFFFU

typedef struct {
    uint16_t soc_ic_deci_pct;   /* Hybrid (BQ76952 DASTATUS6 + OCV), 0..1000 = 0.0..100.0% */
    uint16_t soc_mcu_deci_pct;  /* STM32 software coulomb count,     0..1000 = 0.0..100.0% */
    bool     valid;             /* True once seeded from a valid cell voltage reading */
    bool     ocv_sync_active;   /* True while pack is resting and blending toward OCV */
} BMS_Soc_t;

/* Clears estimator state (call on init and when BQ76952 goes OFFLINE) */
void BMS_SoC_Reset(void);

/* Updates both SoC estimates from the latest BQ76952 snapshot and HAL_GetTick() ms */
void BMS_SoC_Update(const BQ76952_Data_t *data, uint32_t now_ms, BMS_Soc_t *out);

/* Utility: 13-point 3500 mAh NMC/NCA 18650 OCV (mV) -> SoC (0.0 .. 100.0 %) */
float BMS_SoC_LookupOCV(uint16_t cell_mv);

#endif /* INC_BMS_SOC_H_ */
