/*
 * bms_soc.c
 *
 * Hybrid Pack SoC Estimator (OCV + BQ76952 DASTATUS6 hardware Coulomb Counter)
 * plus STM32 software Coulomb Counter for comparison.
 */

#include "bms_soc.h"
#include <math.h>
#include <stdlib.h>

/* Ignore shunt noise below 30 mA when integrating charge */
#define SOC_DEADBAND_MA             30

/* Pack is considered "resting" when |I| < 50 mA continuously for 5 minutes */
#define SOC_REST_CURRENT_MA         50
#define SOC_REST_SETTLE_MS          300000U

/* Gentle first-order blend time constant (seconds) during rest OCV re-sync */
#define SOC_OCV_BLEND_TAU_S         60.0f

/* Top / bottom voltage anchors matching 18650 3.00 V .. 4.20 V operating window */
#define SOC_FULL_CELL_MV            4185U
#define SOC_FULL_TAPER_MA           150
#define SOC_EMPTY_CELL_MV           3000U

/* Reject implausible single-step PASSQ jumps (e.g. after unexpected IC reset) */
#define SOC_MAX_STEP_MAH            500.0

/* Minimum plausible cell voltage to accept an OCV seed (rejects 0 mV / unpowered) */
#define SOC_MIN_SEED_MV             1500U

/*
 * Representative 13-point OCV vs. SoC table for 3500 mAh NMC/NCA 18650 cells
 * (e.g. NCR18650GA / LG MJ1 / Samsung 35E class), scaled to the BMS operating
 * window of 3.00 V (0%) .. 4.20 V (100%).
 */
typedef struct {
    uint16_t mv;
    float    soc_pct;
} OcvPoint_t;

static const OcvPoint_t k_ocv_table[] = {
    { 3000U,   0.0f },
    { 3220U,   5.0f },
    { 3330U,  10.0f },
    { 3450U,  20.0f },
    { 3560U,  30.0f },
    { 3630U,  40.0f },
    { 3710U,  50.0f },
    { 3800U,  60.0f },
    { 3890U,  70.0f },
    { 3990U,  80.0f },
    { 4090U,  90.0f },
    { 4150U,  95.0f },
    { 4200U, 100.0f }
};

#define OCV_TABLE_LEN  (sizeof(k_ocv_table) / sizeof(k_ocv_table[0]))

/* --- Private Estimator State --- */
static bool     s_seeded          = false;
static float    s_soc_ic_pct      = 0.0f;
static float    s_soc_mcu_pct     = 0.0f;
static double   s_prev_passq_mah  = 0.0;
static bool     s_have_passq      = false;
static uint32_t s_last_ms         = 0U;
static uint32_t s_rest_ms         = 0U;

static float clamp_pct(float v) {
    if (v < 0.0f)   return 0.0f;
    if (v > 100.0f) return 100.0f;
    return v;
}

static uint16_t pct_to_deci(float pct) {
    float clamped = clamp_pct(pct);
    int32_t deci = (int32_t)(clamped * 10.0f + 0.5f);
    if (deci < 0)    deci = 0;
    if (deci > 1000) deci = 1000;
    return (uint16_t)deci;
}

float BMS_SoC_LookupOCV(uint16_t cell_mv) {
    if (cell_mv <= k_ocv_table[0].mv) {
        return k_ocv_table[0].soc_pct;
    }
    if (cell_mv >= k_ocv_table[OCV_TABLE_LEN - 1U].mv) {
        return k_ocv_table[OCV_TABLE_LEN - 1U].soc_pct;
    }

    for (size_t i = 0U; i < (OCV_TABLE_LEN - 1U); i++) {
        uint16_t v0 = k_ocv_table[i].mv;
        uint16_t v1 = k_ocv_table[i + 1U].mv;
        if (cell_mv >= v0 && cell_mv <= v1) {
            float frac = (float)(cell_mv - v0) / (float)(v1 - v0);
            return k_ocv_table[i].soc_pct +
                   frac * (k_ocv_table[i + 1U].soc_pct - k_ocv_table[i].soc_pct);
        }
    }

    return 0.0f;
}

void BMS_SoC_Reset(void) {
    s_seeded         = false;
    s_soc_ic_pct     = 0.0f;
    s_soc_mcu_pct    = 0.0f;
    s_prev_passq_mah = 0.0;
    s_have_passq     = false;
    s_last_ms        = 0U;
    s_rest_ms        = 0U;
}

void BMS_SoC_Update(const BQ76952_Data_t *data, uint32_t now_ms, BMS_Soc_t *out) {
    if (out == NULL) {
        return;
    }

    if (data == NULL) {
        out->soc_ic_deci_pct  = BMS_SOC_INVALID;
        out->soc_mcu_deci_pct = BMS_SOC_INVALID;
        out->valid            = false;
        out->ocv_sync_active  = false;
        return;
    }

    /* Find min and max cell voltages across the 4S pack */
    uint16_t min_mv = data->cell_mv[0];
    uint16_t max_mv = data->cell_mv[0];
    for (uint8_t i = 1U; i < 4U; i++) {
        if (data->cell_mv[i] < min_mv) min_mv = data->cell_mv[i];
        if (data->cell_mv[i] > max_mv) max_mv = data->cell_mv[i];
    }

    /* Wait for plausible cell voltages before seeding initial SoC */
    if (!s_seeded) {
        if (min_mv < SOC_MIN_SEED_MV) {
            out->soc_ic_deci_pct  = BMS_SOC_INVALID;
            out->soc_mcu_deci_pct = BMS_SOC_INVALID;
            out->valid            = false;
            out->ocv_sync_active  = false;
            return;
        }

        /* Seed both estimators from conservative minimum-cell OCV */
        float seed_pct   = BMS_SoC_LookupOCV(min_mv);
        s_soc_ic_pct     = seed_pct;
        s_soc_mcu_pct    = seed_pct;
        s_seeded         = true;
        s_last_ms        = now_ms;
        s_rest_ms        = 0U;
        s_have_passq     = data->passq_valid;
        s_prev_passq_mah = data->passq_valid ? data->passq_mah : 0.0;

        out->soc_ic_deci_pct  = pct_to_deci(s_soc_ic_pct);
        out->soc_mcu_deci_pct = pct_to_deci(s_soc_mcu_pct);
        out->valid            = true;
        out->ocv_sync_active  = false;
        return;
    }

    uint32_t dt_ms = now_ms - s_last_ms;
    s_last_ms = now_ms;
    if (dt_ms > 5000U) {
        /* Cap abnormal pauses (e.g. debugger halt) so dt does not create a huge jump */
        dt_ms = 5000U;
    }

    int32_t cur_ma = (int32_t)data->current_ma;
    int32_t abs_ma = (cur_ma < 0) ? -cur_ma : cur_ma;
    double  avg_passq_ma = 0.0;

    /* 1. Update Hybrid SoC (soc_ic) using BQ76952 hardware DASTATUS6 passed charge */
    if (data->passq_valid) {
        if (!s_have_passq) {
            s_prev_passq_mah = data->passq_mah;
            s_have_passq     = true;
        } else {
            double dq_mah = data->passq_mah - s_prev_passq_mah;
            s_prev_passq_mah = data->passq_mah;

            if (fabs(dq_mah) <= SOC_MAX_STEP_MAH && dt_ms > 0U) {
                avg_passq_ma = (fabs(dq_mah) * 3600000.0) / (double)dt_ms;
                if (avg_passq_ma >= (double)SOC_DEADBAND_MA || abs_ma >= SOC_DEADBAND_MA) {
                    s_soc_ic_pct += (float)((dq_mah / (double)BMS_PACK_CAPACITY_MAH) * 100.0);
                }
            }
        }
    } else if (dt_ms > 0U && abs_ma >= SOC_DEADBAND_MA) {
        /* Fallback to CC2 current integration if DASTATUS6 I2C read failed */
        float dq_mah = ((float)cur_ma * (float)dt_ms) / 3600000.0f;
        s_soc_ic_pct += (dq_mah / BMS_PACK_CAPACITY_MAH) * 100.0f;
    }

    /* 2. Update STM32 software Coulomb Counter (soc_mcu) from CC2 current * dt */
    if (dt_ms > 0U && abs_ma >= SOC_DEADBAND_MA) {
        float dq_mcu_mah = ((float)cur_ma * (float)dt_ms) / 3600000.0f;
        s_soc_mcu_pct += (dq_mcu_mah / BMS_PACK_CAPACITY_MAH) * 100.0f;
    }

    /* 3. Hybrid OCV rest re-sync: gently eliminate long-term drift when idle */
    bool is_resting = (abs_ma < SOC_REST_CURRENT_MA) &&
                      (avg_passq_ma < (double)SOC_REST_CURRENT_MA);
    bool ocv_sync   = false;

    if (is_resting) {
        if (s_rest_ms < SOC_REST_SETTLE_MS) {
            uint32_t next_rest = s_rest_ms + dt_ms;
            s_rest_ms = (next_rest > SOC_REST_SETTLE_MS) ? SOC_REST_SETTLE_MS : next_rest;
        }
        if (s_rest_ms >= SOC_REST_SETTLE_MS && dt_ms > 0U) {
            float dt_s    = (float)dt_ms * 0.001f;
            float alpha   = dt_s / (SOC_OCV_BLEND_TAU_S + dt_s);
            float ocv_soc = BMS_SoC_LookupOCV(min_mv);
            s_soc_ic_pct += alpha * (ocv_soc - s_soc_ic_pct);
            ocv_sync      = true;
        }
    } else {
        s_rest_ms = 0U;
    }

    /* 4. Top / bottom endpoint anchors on the hybrid estimator */
    if (((data->safety_status_a & BQ_FAULT_COV_MASK) != 0U) ||
        (max_mv >= SOC_FULL_CELL_MV && cur_ma >= 0 && cur_ma <= SOC_FULL_TAPER_MA)) {
        if (dt_ms > 0U) {
            float dt_s  = (float)dt_ms * 0.001f;
            float alpha = dt_s / (15.0f + dt_s);
            s_soc_ic_pct += alpha * (100.0f - s_soc_ic_pct);
        }
        if ((data->safety_status_a & BQ_FAULT_COV_MASK) != 0U) {
            s_soc_ic_pct = 100.0f;
        }
    }

    if (((data->safety_status_a & BQ_FAULT_CUV_MASK) != 0U) ||
        (min_mv <= SOC_EMPTY_CELL_MV && cur_ma <= 0)) {
        s_soc_ic_pct = 0.0f;
    }

    s_soc_ic_pct  = clamp_pct(s_soc_ic_pct);
    s_soc_mcu_pct = clamp_pct(s_soc_mcu_pct);

    out->soc_ic_deci_pct  = pct_to_deci(s_soc_ic_pct);
    out->soc_mcu_deci_pct = pct_to_deci(s_soc_mcu_pct);
    out->valid            = true;
    out->ocv_sync_active  = ocv_sync;
}
