/*
 * bms_ui.c
 *
 * BMS Dashboard UI (320x240 landscape ST7789 IPS LCD)
 *
 * Updates in place without clearing the whole screen for flicker-free 5 Hz refresh:
 *   Top bar (y=0..27):      Title ("APS380 4S BMS") + status badge (OK/SIM/OFFLINE/FAULT)
 *   Row 1 (y=33):           Pack voltage, signed current, hybrid Pack SoC (%)
 *   Row 2 (y=53):           CHG/DSG MOSFET states + horizontal SoC bar
 *   Row 3 (y=74):           External 103AT-2 NTCs (T1, T2, T3 on P3) + BQ76952 die temp (IC)
 *   Cell rows (y=102..185): C1..C4 voltages, 3.00..4.20 V bars, and yellow BAL flags
 *   Bottom strip (y=204..): Normal banner or active fault list (COV, CUV, OCC, OCD, SCD)
 */

#include "bms_ui.h"
#include "st7789.h"
#include <stdio.h>
#include <string.h>

/* Voltage bar scale matching our 18650 cutoffs (3.00 V .. 4.20 V) */
#define CELL_BAR_MIN_MV     3000U
#define CELL_BAR_MAX_MV     4200U
#define CELL_BAR_X          136U
#define CELL_BAR_W          130U
#define CELL_BAR_H          14U

/* Horizontal SoC bar geometry (Row 2 right side) */
#define SOC_BAR_X           194U
#define SOC_BAR_Y           54U
#define SOC_BAR_W           118U
#define SOC_BAR_H           12U

static void draw_cell_bar(uint16_t y, uint16_t mv) {
    uint16_t fill_w = 0U;
    if (mv > CELL_BAR_MIN_MV) {
        uint32_t clamped = (mv > CELL_BAR_MAX_MV) ? CELL_BAR_MAX_MV : mv;
        fill_w = (uint16_t)(((clamped - CELL_BAR_MIN_MV) * (CELL_BAR_W - 2U))
                            / (CELL_BAR_MAX_MV - CELL_BAR_MIN_MV));
    }

    uint16_t bar_color = COLOR_GREEN;
    if (mv < 3050U || mv > 4180U) {
        bar_color = COLOR_RED;
    } else if (mv < 3250U || mv > 4120U) {
        bar_color = COLOR_YELLOW;
    }

    ST7789_DrawRect(CELL_BAR_X, y, CELL_BAR_W, CELL_BAR_H, COLOR_LIGHTGRAY);
    if (fill_w > 0U) {
        ST7789_FillRect((uint16_t)(CELL_BAR_X + 1U), (uint16_t)(y + 1U),
                        fill_w, (uint16_t)(CELL_BAR_H - 2U), bar_color);
    }
    uint16_t rem = (uint16_t)((CELL_BAR_W - 2U) - fill_w);
    if (rem > 0U) {
        ST7789_FillRect((uint16_t)(CELL_BAR_X + 1U + fill_w), (uint16_t)(y + 1U),
                        rem, (uint16_t)(CELL_BAR_H - 2U), COLOR_DARKGRAY);
    }
}

static uint16_t soc_color_from_deci(uint16_t deci_pct) {
    if (deci_pct < 150U) {
        return COLOR_RED;
    }
    if (deci_pct < 300U) {
        return COLOR_YELLOW;
    }
    return COLOR_GREEN;
}

static void draw_soc_bar(uint16_t deci_pct, bool valid) {
    uint16_t inner_w = (uint16_t)(SOC_BAR_W - 2U);
    uint16_t fill_w  = 0U;
    uint16_t bar_col = COLOR_DARKGRAY;

    if (valid && deci_pct <= 1000U) {
        fill_w  = (uint16_t)(((uint32_t)deci_pct * inner_w) / 1000U);
        bar_col = soc_color_from_deci(deci_pct);
    }

    ST7789_DrawRect(SOC_BAR_X, SOC_BAR_Y, SOC_BAR_W, SOC_BAR_H, COLOR_LIGHTGRAY);
    if (fill_w > 0U) {
        ST7789_FillRect((uint16_t)(SOC_BAR_X + 1U), (uint16_t)(SOC_BAR_Y + 1U),
                        fill_w, (uint16_t)(SOC_BAR_H - 2U), bar_col);
    }
    uint16_t rem = (uint16_t)(inner_w - fill_w);
    if (rem > 0U) {
        ST7789_FillRect((uint16_t)(SOC_BAR_X + 1U + fill_w), (uint16_t)(SOC_BAR_Y + 1U),
                        rem, (uint16_t)(SOC_BAR_H - 2U), COLOR_DARKGRAY);
    }
}

/* Formats an exact 6-character temperature label (e.g. "T1:25C" or "T1:--C") */
static void draw_temp_field(uint16_t x, uint16_t y, const char *prefix,
                            int8_t temp_c, bool valid, bool is_die) {
    char buf[8];
    uint16_t fg = is_die ? COLOR_LIGHTGRAY : COLOR_WHITE;

    if (!valid || temp_c == BQ_TEMP_INVALID_C) {
        snprintf(buf, sizeof(buf), "%s:--C", prefix);
        fg = COLOR_LIGHTGRAY;
    } else {
        if (temp_c >= -9 && temp_c <= 99) {
            snprintf(buf, sizeof(buf), "%s:%2dC", prefix, (int)temp_c);
        } else {
            snprintf(buf, sizeof(buf), "%s:%3d", prefix, (int)temp_c);
        }

        if (is_die) {
            if (temp_c >= 70)      fg = COLOR_RED;
            else if (temp_c >= 55) fg = COLOR_YELLOW;
        } else {
            if (temp_c >= 55 || temp_c <= 0) fg = COLOR_RED;
            else if (temp_c >= 45)           fg = COLOR_YELLOW;
        }
    }

    ST7789_DrawString(x, y, buf, fg, COLOR_BLACK, 2U);
}

void BMS_UI_Init(void) {
    ST7789_FillScreen(COLOR_BLACK);

    /* Top title bar */
    ST7789_FillRect(0U, 0U, ST7789_WIDTH, 28U, COLOR_NAVY);
    ST7789_DrawString(8U, 7U, "APS380 4S BMS", COLOR_WHITE, COLOR_NAVY, 2U);

    /* Section divider lines */
    ST7789_FillRect(8U, 94U, (uint16_t)(ST7789_WIDTH - 16U), 2U, COLOR_DARKGRAY);
    ST7789_FillRect(8U, 195U, (uint16_t)(ST7789_WIDTH - 16U), 2U, COLOR_DARKGRAY);
}

void BMS_UI_Update(const BQ76952_Data_t *data, const BMS_Soc_t *soc,
                   bool bms_online, bool sim_mode) {
    if (data == NULL) {
        return;
    }

    char line[32];
    bool active = (bms_online || sim_mode);

    /* 1. Top-right mode/health badge */
    const char *badge = "  OK   ";
    uint16_t badge_bg = COLOR_DARKGREEN;
    uint16_t badge_fg = COLOR_WHITE;

    if (!active) {
        badge    = "OFFLINE";
        badge_bg = COLOR_ORANGE;
        badge_fg = COLOR_BLACK;
    } else if (data->safety_status_a != 0U) {
        badge    = " FAULT ";
        badge_bg = COLOR_RED;
        badge_fg = COLOR_WHITE;
    } else if (sim_mode) {
        badge    = "  SIM  ";
        badge_bg = COLOR_CYAN;
        badge_fg = COLOR_BLACK;
    }
    ST7789_FillRect(222U, 3U, 90U, 22U, badge_bg);
    ST7789_DrawString(226U, 7U, badge, badge_fg, badge_bg, 2U);

    /* 2. Row 1 (y=33): Pack Voltage, Current, and Hybrid SoC % */
    uint16_t pack_v  = (uint16_t)(data->stack_10mv / 100U);
    uint16_t pack_dv = (uint16_t)(data->stack_10mv % 100U);
    snprintf(line, sizeof(line), "V:%2u.%02uV", (unsigned int)pack_v, (unsigned int)pack_dv);
    ST7789_DrawString(8U, 33U, line, COLOR_WHITE, COLOR_BLACK, 2U);

    int32_t cur_ma   = data->current_ma;
    char cur_sign    = (cur_ma < 0) ? '-' : '+';
    uint32_t abs_ma  = (cur_ma < 0) ? (uint32_t)(-cur_ma) : (uint32_t)cur_ma;
    uint32_t cur_a   = abs_ma / 1000U;
    uint32_t cur_ca  = (abs_ma % 1000U) / 10U;
    if (cur_a < 10U) {
        snprintf(line, sizeof(line), "I:%c%u.%02uA", cur_sign,
                 (unsigned int)cur_a, (unsigned int)cur_ca);
    } else {
        snprintf(line, sizeof(line), "I:%c%2u.%uA", cur_sign,
                 (unsigned int)cur_a, (unsigned int)(cur_ca / 10U));
    }
    ST7789_DrawString(112U, 33U, line, COLOR_CYAN, COLOR_BLACK, 2U);

    bool soc_ok = (active && soc != NULL && soc->valid && soc->soc_ic_deci_pct <= 1000U);
    if (soc_ok) {
        uint16_t soc_whole = (uint16_t)((soc->soc_ic_deci_pct + 5U) / 10U);
        snprintf(line, sizeof(line), "SOC:%3u%%", (unsigned int)soc_whole);
        ST7789_DrawString(216U, 33U, line, soc_color_from_deci(soc->soc_ic_deci_pct),
                          COLOR_BLACK, 2U);
    } else {
        ST7789_DrawString(216U, 33U, "SOC: --%", COLOR_LIGHTGRAY, COLOR_BLACK, 2U);
    }

    /* 3. Row 2 (y=53): FET States + SoC Bar */
    bool chg_on = (data->fet_status & BQ_FET_CHG_MASK) != 0U;
    bool dsg_on = (data->fet_status & BQ_FET_DSG_MASK) != 0U;
    ST7789_DrawString(8U, 53U, chg_on ? "CHG:ON " : "CHG:OFF",
                      chg_on ? COLOR_GREEN : COLOR_RED, COLOR_BLACK, 2U);
    ST7789_DrawString(100U, 53U, dsg_on ? "DSG:ON " : "DSG:OFF",
                      dsg_on ? COLOR_GREEN : COLOR_RED, COLOR_BLACK, 2U);
    draw_soc_bar(soc_ok ? soc->soc_ic_deci_pct : 0U, soc_ok);

    /* 4. Row 3 (y=74): 3 External NTC Temps (T1..T3 on P3) + BQ76952 Die Temp (IC) */
    draw_temp_field(8U,   74U, "T1", data->ext_temp_c[0],
                    active && ((data->ext_temp_valid & (1U << 0)) != 0U), false);
    draw_temp_field(86U,  74U, "T2", data->ext_temp_c[1],
                    active && ((data->ext_temp_valid & (1U << 1)) != 0U), false);
    draw_temp_field(164U, 74U, "T3", data->ext_temp_c[2],
                    active && ((data->ext_temp_valid & (1U << 2)) != 0U), false);
    draw_temp_field(242U, 74U, "IC", data->temp_c, active, true);

    /* 5. Four Cell Rows (C1..C4) */
    for (uint8_t i = 0U; i < 4U; i++) {
        uint16_t row_y = (uint16_t)(102U + (i * 23U));
        uint16_t mv    = data->cell_mv[i];
        snprintf(line, sizeof(line), "C%u:%u.%03uV",
                 (unsigned int)(i + 1U),
                 (unsigned int)(mv / 1000U),
                 (unsigned int)(mv % 1000U));
        ST7789_DrawString(10U, row_y, line, COLOR_WHITE, COLOR_BLACK, 2U);

        draw_cell_bar(row_y, mv);

        bool bal = (data->bal_mask & (1U << i)) != 0U;
        ST7789_DrawString(274U, row_y, bal ? "BAL" : "   ",
                          COLOR_YELLOW, COLOR_BLACK, 2U);
    }

    /* 6. Bottom Status / Fault Strip */
    if (!active) {
        ST7789_FillRect(0U, 204U, ST7789_WIDTH, 36U, COLOR_ORANGE);
        ST7789_DrawString(14U, 214U, "BQ76952 NOT RESPONDING", COLOR_BLACK, COLOR_ORANGE, 2U);
    } else if (data->safety_status_a == 0U) {
        ST7789_FillRect(0U, 204U, ST7789_WIDTH, 36U, COLOR_DARKGREEN);
        ST7789_DrawString(14U, 214U, "STATUS: ALL NORMAL     ", COLOR_WHITE, COLOR_DARKGREEN, 2U);
    } else {
        char faults[28] = "FLT:";
        if (data->safety_status_a & BQ_FAULT_COV_MASK)  strcat(faults, " COV");
        if (data->safety_status_a & BQ_FAULT_CUV_MASK)  strcat(faults, " CUV");
        if (data->safety_status_a & BQ_FAULT_OCC_MASK)  strcat(faults, " OCC");
        if (data->safety_status_a & (BQ_FAULT_OCD1_MASK | BQ_FAULT_OCD2_MASK)) strcat(faults, " OCD");
        if (data->safety_status_a & BQ_FAULT_SCD_MASK)  strcat(faults, " SCD");

        ST7789_FillRect(0U, 204U, ST7789_WIDTH, 36U, COLOR_DARKRED);
        ST7789_DrawString(10U, 214U, faults, COLOR_WHITE, COLOR_DARKRED, 2U);
    }
}
