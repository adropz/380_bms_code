/*
 * bms_ui.c
 *
 *  Created on: 2026年11月24日
 *      Author: shaoj
 *
 *
 */

//BMS Dashboard UI

//The dashboard updates in place without clearing the whole screen, keeping refresh flicker-free at 5 Hz:
//
//Top bar: Title (APS380 4S BMS) and mode/health badge (OK, SIM, OFFLINE, or FAULT).
//
//Pack summary: Stack voltage, signed current (+ charge / - discharge), internal die temperature, and CHG/DSG MOSFET states.
//
//Cell rows (C1–C4): Millivolt readout, horizontal voltage bar scaled from 3.00 V to 4.20 V, and a yellow BAL indicator when passive balancing is active on that cell.
//
//Bottom status strip: Green normal bar or red fault list (COV, CUV, OCC, OCD, SCD).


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

void BMS_UI_Init(void) {
    ST7789_FillScreen(COLOR_BLACK);

    /* Top title bar */
    ST7789_FillRect(0U, 0U, ST7789_WIDTH, 32U, COLOR_NAVY);
    ST7789_DrawString(10U, 9U, "APS380 4S BMS", COLOR_WHITE, COLOR_NAVY, 2U);

    /* Section divider lines */
    ST7789_FillRect(8U, 96U, (uint16_t)(ST7789_WIDTH - 16U), 2U, COLOR_DARKGRAY);
    ST7789_FillRect(8U, 200U, (uint16_t)(ST7789_WIDTH - 16U), 2U, COLOR_DARKGRAY);
}

void BMS_UI_Update(const BQ76952_Data_t *data, bool bms_online, bool sim_mode) {
    if (data == NULL) {
        return;
    }

    char line[32];

    /* 1. Top-right mode/health badge */
    const char *badge = "  OK   ";
    uint16_t badge_bg = COLOR_DARKGREEN;
    uint16_t badge_fg = COLOR_WHITE;

    if (!bms_online && !sim_mode) {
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
    ST7789_FillRect(222U, 4U, 90U, 24U, badge_bg);
    ST7789_DrawString(226U, 9U, badge, badge_fg, badge_bg, 2U);

    /* 2. Pack Voltage & Current (Row 1) */
    uint16_t pack_v  = (uint16_t)(data->stack_10mv / 100U);
    uint16_t pack_dv = (uint16_t)(data->stack_10mv % 100U);
    snprintf(line, sizeof(line), "PACK:%2u.%02uV", (unsigned int)pack_v, (unsigned int)pack_dv);
    ST7789_DrawString(10U, 42U, line, COLOR_WHITE, COLOR_BLACK, 2U);

    int32_t cur_ma   = data->current_ma;
    char cur_sign    = (cur_ma < 0) ? '-' : '+';
    uint32_t abs_ma  = (cur_ma < 0) ? (uint32_t)(-cur_ma) : (uint32_t)cur_ma;
    uint32_t cur_a   = abs_ma / 1000U;
    uint32_t cur_ca  = (abs_ma % 1000U) / 10U;
    snprintf(line, sizeof(line), "I:%c%u.%02uA ", cur_sign,
             (unsigned int)cur_a, (unsigned int)cur_ca);
    ST7789_DrawString(170U, 42U, line, COLOR_CYAN, COLOR_BLACK, 2U);

    /* 3. FET States & Internal Temp (Row 2) */
    bool chg_on = (data->fet_status & BQ_FET_CHG_MASK) != 0U;
    bool dsg_on = (data->fet_status & BQ_FET_DSG_MASK) != 0U;
    ST7789_DrawString(10U, 70U, chg_on ? "CHG:ON " : "CHG:OFF",
                      chg_on ? COLOR_GREEN : COLOR_RED, COLOR_BLACK, 2U);
    ST7789_DrawString(106U, 70U, dsg_on ? "DSG:ON " : "DSG:OFF",
                      dsg_on ? COLOR_GREEN : COLOR_RED, COLOR_BLACK, 2U);

    int32_t t_dc   = data->temp_deci_c;
    char t_sign    = (t_dc < 0) ? '-' : ' ';
    uint32_t abs_t = (t_dc < 0) ? (uint32_t)(-t_dc) : (uint32_t)t_dc;
    snprintf(line, sizeof(line), "T:%c%2u.%uC", t_sign,
             (unsigned int)(abs_t / 10U), (unsigned int)(abs_t % 10U));
    ST7789_DrawString(208U, 70U, line, COLOR_LIGHTGRAY, COLOR_BLACK, 2U);

    /* 4. Four Cell Rows (C1..C4) */
    for (uint8_t i = 0U; i < 4U; i++) {
        uint16_t row_y = (uint16_t)(106U + (i * 23U));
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

    /* 5. Bottom Status / Fault Strip */
    if (!bms_online && !sim_mode) {
        ST7789_FillRect(0U, 206U, ST7789_WIDTH, 34U, COLOR_ORANGE);
        ST7789_DrawString(14U, 216U, "BQ76952 NOT RESPONDING", COLOR_BLACK, COLOR_ORANGE, 2U);
    } else if (data->safety_status_a == 0U) {
        ST7789_FillRect(0U, 206U, ST7789_WIDTH, 34U, COLOR_DARKGREEN);
        ST7789_DrawString(14U, 216U, "STATUS: ALL NORMAL     ", COLOR_WHITE, COLOR_DARKGREEN, 2U);
    } else {
        char faults[28] = "FLT:";
        if (data->safety_status_a & BQ_FAULT_COV_MASK)  strcat(faults, " COV");
        if (data->safety_status_a & BQ_FAULT_CUV_MASK)  strcat(faults, " CUV");
        if (data->safety_status_a & BQ_FAULT_OCC_MASK)  strcat(faults, " OCC");
        if (data->safety_status_a & (BQ_FAULT_OCD1_MASK | BQ_FAULT_OCD2_MASK)) strcat(faults, " OCD");
        if (data->safety_status_a & BQ_FAULT_SCD_MASK)  strcat(faults, " SCD");

        ST7789_FillRect(0U, 206U, ST7789_WIDTH, 34U, COLOR_DARKRED);
        ST7789_DrawString(10U, 216U, faults, COLOR_WHITE, COLOR_DARKRED, 2U);
    }
}

