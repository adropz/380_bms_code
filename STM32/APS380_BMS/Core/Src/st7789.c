/*
 * st7789.c
 *
 *  Created on: 2026年11月24日
 *      Author: shaoj
 */

//ST7789 SPI LCD Driver

//This driver uses 16-bit RGB565 color mode over 10 Mbit/s SPI1 bus, includes a compact built-in 5×7 font,
//	and streams pixel rows through a small 640-byte buffer so it uses minimal RAM on the STM32G431RBT6.
//Because P1 header ties the backlight pin (BL) directly to +3V3, no backlight GPIO control is needed.

#include "st7789.h"
#include <string.h>

/* ST7789 Commands */
#define ST7789_CMD_SWRESET  0x01U
#define ST7789_CMD_SLPOUT   0x11U
#define ST7789_CMD_NORON    0x13U
#define ST7789_CMD_INVON    0x21U
#define ST7789_CMD_DISPON   0x29U
#define ST7789_CMD_CASET    0x2AU
#define ST7789_CMD_RASET    0x2BU
#define ST7789_CMD_RAMWR    0x2CU
#define ST7789_CMD_MADCTL   0x36U
#define ST7789_CMD_COLMOD   0x3AU

/* Landscape rotation: change to 0xA0 if screen appears upside down */
#define ST7789_MADCTL_LANDSCAPE  0x70U

static SPI_HandleTypeDef *s_hspi = NULL;

/* Reusable 1-line pixel buffer (320 pixels * 2 bytes = 640 bytes) */
static uint8_t s_line_buf[ST7789_WIDTH * 2U];

/* --- GPIO & SPI Helpers --- */

static inline void cs_low(void) {
    HAL_GPIO_WritePin(LCD_CS_GPIO_Port, LCD_CS_Pin, GPIO_PIN_RESET);
}

static inline void cs_high(void) {
    HAL_GPIO_WritePin(LCD_CS_GPIO_Port, LCD_CS_Pin, GPIO_PIN_SET);
}

static inline void dc_cmd(void) {
    HAL_GPIO_WritePin(LCD_DC_GPIO_Port, LCD_DC_Pin, GPIO_PIN_RESET);
}

static inline void dc_data(void) {
    HAL_GPIO_WritePin(LCD_DC_GPIO_Port, LCD_DC_Pin, GPIO_PIN_SET);
}

static void lcd_write_cmd(uint8_t cmd) {
    cs_low();
    dc_cmd();
    HAL_SPI_Transmit(s_hspi, &cmd, 1U, HAL_MAX_DELAY);
    cs_high();
}

static void lcd_write_data(const uint8_t *data, uint16_t len) {
    if (len == 0U) {
        return;
    }
    cs_low();
    dc_data();
    HAL_SPI_Transmit(s_hspi, (uint8_t *)data, len, HAL_MAX_DELAY);
    cs_high();
}

static void lcd_write_u8(uint8_t val) {
    lcd_write_data(&val, 1U);
}

static void lcd_set_window(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1) {
    uint8_t col[4] = {
        (uint8_t)(x0 >> 8), (uint8_t)(x0 & 0xFFU),
        (uint8_t)(x1 >> 8), (uint8_t)(x1 & 0xFFU)
    };
    uint8_t row[4] = {
        (uint8_t)(y0 >> 8), (uint8_t)(y0 & 0xFFU),
        (uint8_t)(y1 >> 8), (uint8_t)(y1 & 0xFFU)
    };

    lcd_write_cmd(ST7789_CMD_CASET);
    lcd_write_data(col, 4U);

    lcd_write_cmd(ST7789_CMD_RASET);
    lcd_write_data(row, 4U);

    lcd_write_cmd(ST7789_CMD_RAMWR);
}

/* --- Compact Row-Major 5x7 Glyph Lookup (Bits 4..0 = Left..Right) --- */

static void get_glyph_5x7(char c, uint8_t r[7]) {
    if (c >= 'a' && c <= 'z') {
        c = (char)(c - ('a' - 'A'));
    }

    static const uint8_t k_blank[7] = {0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U};
    const uint8_t *src = k_blank;

    static const uint8_t g_0[7] = {0x0EU, 0x11U, 0x13U, 0x15U, 0x19U, 0x11U, 0x0EU};
    static const uint8_t g_1[7] = {0x04U, 0x0CU, 0x04U, 0x04U, 0x04U, 0x04U, 0x0EU};
    static const uint8_t g_2[7] = {0x0EU, 0x11U, 0x01U, 0x06U, 0x08U, 0x10U, 0x1FU};
    static const uint8_t g_3[7] = {0x1EU, 0x01U, 0x01U, 0x0EU, 0x01U, 0x01U, 0x1EU};
    static const uint8_t g_4[7] = {0x02U, 0x06U, 0x0AU, 0x12U, 0x1FU, 0x02U, 0x02U};
    static const uint8_t g_5[7] = {0x1FU, 0x10U, 0x1EU, 0x01U, 0x01U, 0x11U, 0x0EU};
    static const uint8_t g_6[7] = {0x06U, 0x08U, 0x10U, 0x1EU, 0x11U, 0x11U, 0x0EU};
    static const uint8_t g_7[7] = {0x1FU, 0x01U, 0x02U, 0x04U, 0x08U, 0x08U, 0x08U};
    static const uint8_t g_8[7] = {0x0EU, 0x11U, 0x11U, 0x0EU, 0x11U, 0x11U, 0x0EU};
    static const uint8_t g_9[7] = {0x0EU, 0x11U, 0x11U, 0x0FU, 0x01U, 0x02U, 0x0CU};

    static const uint8_t g_A[7] = {0x04U, 0x0AU, 0x11U, 0x11U, 0x1FU, 0x11U, 0x11U};
    static const uint8_t g_B[7] = {0x1EU, 0x11U, 0x11U, 0x1EU, 0x11U, 0x11U, 0x1EU};
    static const uint8_t g_C[7] = {0x0EU, 0x11U, 0x10U, 0x10U, 0x10U, 0x11U, 0x0EU};
    static const uint8_t g_D[7] = {0x1CU, 0x12U, 0x11U, 0x11U, 0x11U, 0x12U, 0x1CU};
    static const uint8_t g_E[7] = {0x1FU, 0x10U, 0x10U, 0x1EU, 0x10U, 0x10U, 0x1FU};
    static const uint8_t g_F[7] = {0x1FU, 0x10U, 0x10U, 0x1EU, 0x10U, 0x10U, 0x10U};
    static const uint8_t g_G[7] = {0x0EU, 0x11U, 0x10U, 0x17U, 0x11U, 0x11U, 0x0FU};
    static const uint8_t g_H[7] = {0x11U, 0x11U, 0x11U, 0x1FU, 0x11U, 0x11U, 0x11U};
    static const uint8_t g_I[7] = {0x0EU, 0x04U, 0x04U, 0x04U, 0x04U, 0x04U, 0x0EU};
    static const uint8_t g_J[7] = {0x07U, 0x02U, 0x02U, 0x02U, 0x12U, 0x12U, 0x0CU};
    static const uint8_t g_K[7] = {0x11U, 0x12U, 0x14U, 0x18U, 0x14U, 0x12U, 0x11U};
    static const uint8_t g_L[7] = {0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x10U, 0x1FU};
    static const uint8_t g_M[7] = {0x11U, 0x1BU, 0x15U, 0x15U, 0x11U, 0x11U, 0x11U};
    static const uint8_t g_N[7] = {0x11U, 0x19U, 0x15U, 0x13U, 0x11U, 0x11U, 0x11U};
    static const uint8_t g_O[7] = {0x0EU, 0x11U, 0x11U, 0x11U, 0x11U, 0x11U, 0x0EU};
    static const uint8_t g_P[7] = {0x1EU, 0x11U, 0x11U, 0x1EU, 0x10U, 0x10U, 0x10U};
    static const uint8_t g_Q[7] = {0x0EU, 0x11U, 0x11U, 0x11U, 0x15U, 0x12U, 0x0DU};
    static const uint8_t g_R[7] = {0x1EU, 0x11U, 0x11U, 0x1EU, 0x14U, 0x12U, 0x11U};
    static const uint8_t g_S[7] = {0x0FU, 0x10U, 0x10U, 0x0EU, 0x01U, 0x01U, 0x1EU};
    static const uint8_t g_T[7] = {0x1FU, 0x04U, 0x04U, 0x04U, 0x04U, 0x04U, 0x04U};
    static const uint8_t g_U[7] = {0x11U, 0x11U, 0x11U, 0x11U, 0x11U, 0x11U, 0x0EU};
    static const uint8_t g_V[7] = {0x11U, 0x11U, 0x11U, 0x11U, 0x11U, 0x0AU, 0x04U};
    static const uint8_t g_W[7] = {0x11U, 0x11U, 0x11U, 0x15U, 0x15U, 0x1BU, 0x11U};
    static const uint8_t g_X[7] = {0x11U, 0x11U, 0x0AU, 0x04U, 0x0AU, 0x11U, 0x11U};
    static const uint8_t g_Y[7] = {0x11U, 0x11U, 0x0AU, 0x04U, 0x04U, 0x04U, 0x04U};
    static const uint8_t g_Z[7] = {0x1FU, 0x01U, 0x02U, 0x04U, 0x08U, 0x10U, 0x1FU};

    static const uint8_t g_dot[7]   = {0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x0CU, 0x0CU};
    static const uint8_t g_colon[7] = {0x00U, 0x0CU, 0x0CU, 0x00U, 0x0CU, 0x0CU, 0x00U};
    static const uint8_t g_minus[7] = {0x00U, 0x00U, 0x00U, 0x1FU, 0x00U, 0x00U, 0x00U};
    static const uint8_t g_plus[7]  = {0x00U, 0x04U, 0x04U, 0x1FU, 0x04U, 0x04U, 0x00U};
    static const uint8_t g_slash[7] = {0x01U, 0x02U, 0x02U, 0x04U, 0x08U, 0x08U, 0x10U};
    static const uint8_t g_bang[7]  = {0x04U, 0x04U, 0x04U, 0x04U, 0x04U, 0x00U, 0x04U};
    static const uint8_t g_pct[7]   = {0x19U, 0x19U, 0x02U, 0x04U, 0x08U, 0x13U, 0x13U};

    switch (c) {
        case '0': src = g_0; break;
        case '1': src = g_1; break;
        case '2': src = g_2; break;
        case '3': src = g_3; break;
        case '4': src = g_4; break;
        case '5': src = g_5; break;
        case '6': src = g_6; break;
        case '7': src = g_7; break;
        case '8': src = g_8; break;
        case '9': src = g_9; break;
        case 'A': src = g_A; break;
        case 'B': src = g_B; break;
        case 'C': src = g_C; break;
        case 'D': src = g_D; break;
        case 'E': src = g_E; break;
        case 'F': src = g_F; break;
        case 'G': src = g_G; break;
        case 'H': src = g_H; break;
        case 'I': src = g_I; break;
        case 'J': src = g_J; break;
        case 'K': src = g_K; break;
        case 'L': src = g_L; break;
        case 'M': src = g_M; break;
        case 'N': src = g_N; break;
        case 'O': src = g_O; break;
        case 'P': src = g_P; break;
        case 'Q': src = g_Q; break;
        case 'R': src = g_R; break;
        case 'S': src = g_S; break;
        case 'T': src = g_T; break;
        case 'U': src = g_U; break;
        case 'V': src = g_V; break;
        case 'W': src = g_W; break;
        case 'X': src = g_X; break;
        case 'Y': src = g_Y; break;
        case 'Z': src = g_Z; break;
        case '.': src = g_dot; break;
        case ':': src = g_colon; break;
        case '-': src = g_minus; break;
        case '+': src = g_plus; break;
        case '/': src = g_slash; break;
        case '!': src = g_bang; break;
        case '%': src = g_pct; break;
        default:  src = k_blank; break;
    }

    memcpy(r, src, 7U);
}

/* --- Public API --- */

void ST7789_Init(SPI_HandleTypeDef *hspi) {
    s_hspi = hspi;
    cs_high();

    /* Hardware reset pulse on PA8 (LCD_RST) */
    HAL_GPIO_WritePin(LCD_RST_GPIO_Port, LCD_RST_Pin, GPIO_PIN_RESET);
    HAL_Delay(20);
    HAL_GPIO_WritePin(LCD_RST_GPIO_Port, LCD_RST_Pin, GPIO_PIN_SET);
    HAL_Delay(120);

    lcd_write_cmd(ST7789_CMD_SWRESET);
    HAL_Delay(150);

    lcd_write_cmd(ST7789_CMD_SLPOUT);
    HAL_Delay(120);

    /* 16-bit RGB565 pixel format */
    lcd_write_cmd(ST7789_CMD_COLMOD);
    lcd_write_u8(0x55U);

    /* Landscape orientation */
    lcd_write_cmd(ST7789_CMD_MADCTL);
    lcd_write_u8(ST7789_MADCTL_LANDSCAPE);

    /* Color inversion ON (required for IPS ST7789 modules) */
    lcd_write_cmd(ST7789_CMD_INVON);

    lcd_write_cmd(ST7789_CMD_NORON);
    HAL_Delay(10);

    lcd_write_cmd(ST7789_CMD_DISPON);
    HAL_Delay(20);

    ST7789_FillScreen(COLOR_BLACK);
}

void ST7789_FillRect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color) {
    if (s_hspi == NULL || w == 0U || h == 0U || x >= ST7789_WIDTH || y >= ST7789_HEIGHT) {
        return;
    }
    if ((uint32_t)x + w > ST7789_WIDTH) {
        w = (uint16_t)(ST7789_WIDTH - x);
    }
    if ((uint32_t)y + h > ST7789_HEIGHT) {
        h = (uint16_t)(ST7789_HEIGHT - y);
    }

    uint8_t hi = (uint8_t)(color >> 8);
    uint8_t lo = (uint8_t)(color & 0xFFU);
    for (uint16_t i = 0U; i < w; i++) {
        s_line_buf[i * 2U]      = hi;
        s_line_buf[i * 2U + 1U] = lo;
    }

    lcd_set_window(x, y, (uint16_t)(x + w - 1U), (uint16_t)(y + h - 1U));

    cs_low();
    dc_data();
    for (uint16_t row = 0U; row < h; row++) {
        HAL_SPI_Transmit(s_hspi, s_line_buf, (uint16_t)(w * 2U), HAL_MAX_DELAY);
    }
    cs_high();
}

void ST7789_FillScreen(uint16_t color) {
    ST7789_FillRect(0U, 0U, ST7789_WIDTH, ST7789_HEIGHT, color);
}

void ST7789_DrawRect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color) {
    if (w < 2U || h < 2U) {
        return;
    }
    ST7789_FillRect(x, y, w, 1U, color);
    ST7789_FillRect(x, (uint16_t)(y + h - 1U), w, 1U, color);
    ST7789_FillRect(x, y, 1U, h, color);
    ST7789_FillRect((uint16_t)(x + w - 1U), y, 1U, h, color);
}

void ST7789_DrawChar(uint16_t x, uint16_t y, char c, uint16_t fg, uint16_t bg, uint8_t scale) {
    if (s_hspi == NULL || scale == 0U) {
        return;
    }
    if (scale > 4U) {
        scale = 4U;
    }

    /* 6-pixel cell width (5 glyph pixels + 1 spacing column), 7-pixel height */
    uint16_t char_w = (uint16_t)(6U * scale);
    uint16_t char_h = (uint16_t)(7U * scale);
    if ((uint32_t)x + char_w > ST7789_WIDTH || (uint32_t)y + char_h > ST7789_HEIGHT) {
        return;
    }

    uint8_t glyph[7];
    get_glyph_5x7(c, glyph);

    uint8_t fg_hi = (uint8_t)(fg >> 8);
    uint8_t fg_lo = (uint8_t)(fg & 0xFFU);
    uint8_t bg_hi = (uint8_t)(bg >> 8);
    uint8_t bg_lo = (uint8_t)(bg & 0xFFU);

    lcd_set_window(x, y, (uint16_t)(x + char_w - 1U), (uint16_t)(y + char_h - 1U));

    cs_low();
    dc_data();
    for (uint8_t row = 0U; row < 7U; row++) {
        uint16_t idx = 0U;
        for (uint8_t col = 0U; col < 6U; col++) {
            uint8_t on = (col < 5U) ? (uint8_t)((glyph[row] >> (4U - col)) & 0x01U) : 0U;
            uint8_t hi = on ? fg_hi : bg_hi;
            uint8_t lo = on ? fg_lo : bg_lo;
            for (uint8_t sx = 0U; sx < scale; sx++) {
                s_line_buf[idx++] = hi;
                s_line_buf[idx++] = lo;
            }
        }
        for (uint8_t sy = 0U; sy < scale; sy++) {
            HAL_SPI_Transmit(s_hspi, s_line_buf, idx, HAL_MAX_DELAY);
        }
    }
    cs_high();
}

void ST7789_DrawString(uint16_t x, uint16_t y, const char *str, uint16_t fg, uint16_t bg, uint8_t scale) {
    if (str == NULL || scale == 0U) {
        return;
    }
    uint16_t step = (uint16_t)(6U * scale);
    while (*str != '\0') {
        if ((uint32_t)x + step > ST7789_WIDTH) {
            break;
        }
        ST7789_DrawChar(x, y, *str, fg, bg, scale);
        x = (uint16_t)(x + step);
        str++;
    }
}


