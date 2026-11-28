/*
 * soft_i2c.h
 *
 *  Created on: 2026年11月23日
 *      Author: shaoj
 */

#ifndef INC_SOFT_I2C_H_
#define INC_SOFT_I2C_H_

#include "main.h"
#include <stdint.h>
#include <stdbool.h>

/* 10 us half-period = ~50 kHz I2C clock (safe margin with 4.7k pull-ups) */
#define SOFT_I2C_HALF_PERIOD_US    10U
/* Max time to wait if BQ76952 stretches the clock (us) */
#define SOFT_I2C_STRETCH_TIMEOUT   5000U

void SoftI2C_Init(TIM_HandleTypeDef *htim_us);
void SoftI2C_DelayUs(uint16_t us);
void SoftI2C_RecoverBus(void);

bool SoftI2C_WriteReg(uint8_t addr_8bit, uint8_t reg, const uint8_t *data, uint16_t len);
bool SoftI2C_ReadReg(uint8_t addr_8bit, uint8_t reg, uint8_t *data, uint16_t len);


#endif /* INC_SOFT_I2C_H_ */
