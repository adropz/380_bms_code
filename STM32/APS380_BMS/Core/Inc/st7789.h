/*
 * st7789.h
 *
 *  Created on: 2026年11月24日
 *      Author: shaoj
 */

//ST7789 SPI LCD Driver

//This driver uses 16-bit RGB565 color mode over 10 Mbit/s SPI1 bus, includes a compact built-in 5×7 font,
//	and streams pixel rows through a small 640-byte buffer so it uses minimal RAM on the STM32G431RBT6.
//Because P1 header ties the backlight pin (BL) directly to +3V3, no backlight GPIO control is needed.

#ifndef INC_ST7789_H_
#define INC_ST7789_H_

#include "main.h"
#include <stdint.h>

/* Landscape 320x240 layout for the 2-inch IPS ST7789 panel */
#define ST7789_WIDTH        320U
#define ST7789_HEIGHT       240U

/* Common RGB565 colors */
#define COLOR_BLACK         0x0000U
#define COLOR_WHITE         0xFFFFU
#define COLOR_NAVY          0x0010U
#define COLOR_DARKGRAY      0x2104U
#define COLOR_LIGHTGRAY     0x8410U
#define COLOR_GREEN         0x07E0U
#define COLOR_DARKGREEN     0x0320U
#define COLOR_RED           0xF800U
#define COLOR_DARKRED       0x7800U
#define COLOR_YELLOW        0xFFE0U
#define COLOR_ORANGE        0xFD20U
#define COLOR_CYAN          0x07FFU

void ST7789_Init(SPI_HandleTypeDef *hspi);
void ST7789_FillScreen(uint16_t color);
void ST7789_FillRect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color);
void ST7789_DrawRect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color);
void ST7789_DrawChar(uint16_t x, uint16_t y, char c, uint16_t fg, uint16_t bg, uint8_t scale);
void ST7789_DrawString(uint16_t x, uint16_t y, const char *str, uint16_t fg, uint16_t bg, uint8_t scale);

#endif /* INC_ST7789_H_ */
