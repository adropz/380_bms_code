/*
 * soft_i2c.c
 *
 *  Created on: 2026年11月23日
 *      Author: shaoj
 */

#include "soft_i2c.h"

static TIM_HandleTypeDef *s_htim = NULL;

/* Open-drain helpers: SET releases the line high (via external 4.7k pull-up) */
static inline void scl_high(void) {
    HAL_GPIO_WritePin(BMS_SCL_GPIO_Port, BMS_SCL_Pin, GPIO_PIN_SET);
}

static inline void scl_low(void) {
    HAL_GPIO_WritePin(BMS_SCL_GPIO_Port, BMS_SCL_Pin, GPIO_PIN_RESET);
}

static inline void sda_high(void) {
    HAL_GPIO_WritePin(BMS_SDA_GPIO_Port, BMS_SDA_Pin, GPIO_PIN_SET);
}

static inline void sda_low(void) {
    HAL_GPIO_WritePin(BMS_SDA_GPIO_Port, BMS_SDA_Pin, GPIO_PIN_RESET);
}

static inline uint8_t scl_read(void) {
    return (HAL_GPIO_ReadPin(BMS_SCL_GPIO_Port, BMS_SCL_Pin) == GPIO_PIN_SET) ? 1U : 0U;
}

static inline uint8_t sda_read(void) {
    return (HAL_GPIO_ReadPin(BMS_SDA_GPIO_Port, BMS_SDA_Pin) == GPIO_PIN_SET) ? 1U : 0U;
}

void SoftI2C_Init(TIM_HandleTypeDef *htim_us) {
    s_htim = htim_us;
    HAL_TIM_Base_Start(s_htim);
    scl_high();
    sda_high();
}

void SoftI2C_DelayUs(uint16_t us) {
    if (s_htim == NULL) {
        return;
    }
    uint16_t start = (uint16_t)__HAL_TIM_GET_COUNTER(s_htim);
    while ((uint16_t)((uint16_t)__HAL_TIM_GET_COUNTER(s_htim) - start) < us) {
        /* Busy-wait using 1 MHz TIM6 counter */
    }
}

/* Release SCL and wait for BQ76952 clock stretching to finish */
static bool scl_release_and_wait(void) {
    scl_high();
    uint16_t waited = 0;
    while (scl_read() == 0U) {
        SoftI2C_DelayUs(5U);
        waited += 5U;
        if (waited >= SOFT_I2C_STRETCH_TIMEOUT) {
            return false;
        }
    }
    return true;
}

static void i2c_start(void) {
    sda_high();
    scl_release_and_wait();
    SoftI2C_DelayUs(SOFT_I2C_HALF_PERIOD_US);
    sda_low();
    SoftI2C_DelayUs(SOFT_I2C_HALF_PERIOD_US);
    scl_low();
}

static void i2c_stop(void) {
    sda_low();
    SoftI2C_DelayUs(SOFT_I2C_HALF_PERIOD_US);
    scl_release_and_wait();
    SoftI2C_DelayUs(SOFT_I2C_HALF_PERIOD_US);
    sda_high();
    SoftI2C_DelayUs(SOFT_I2C_HALF_PERIOD_US);
}

static bool i2c_write_byte(uint8_t byte) {
    for (uint8_t i = 0; i < 8U; i++) {
        if ((byte & 0x80U) != 0U) {
            sda_high();
        } else {
            sda_low();
        }
        SoftI2C_DelayUs(SOFT_I2C_HALF_PERIOD_US);
        if (!scl_release_and_wait()) {
            return false;
        }
        SoftI2C_DelayUs(SOFT_I2C_HALF_PERIOD_US);
        scl_low();
        byte <<= 1;
    }

    /* Release SDA to read ACK bit (0 = ACK, 1 = NACK) */
    sda_high();
    SoftI2C_DelayUs(SOFT_I2C_HALF_PERIOD_US);
    if (!scl_release_and_wait()) {
        return false;
    }
    SoftI2C_DelayUs(SOFT_I2C_HALF_PERIOD_US);
    bool ack = (sda_read() == 0U);
    scl_low();
    return ack;
}

static bool i2c_read_byte(uint8_t *out_byte, bool send_ack) {
    uint8_t byte = 0U;
    sda_high(); /* Release SDA so slave can drive it */

    for (uint8_t i = 0; i < 8U; i++) {
        SoftI2C_DelayUs(SOFT_I2C_HALF_PERIOD_US);
        if (!scl_release_and_wait()) {
            return false;
        }
        SoftI2C_DelayUs(SOFT_I2C_HALF_PERIOD_US);
        byte <<= 1;
        if (sda_read() != 0U) {
            byte |= 0x01U;
        }
        scl_low();
    }

    /* Master drives ACK (low) or NACK (high) */
    if (send_ack) {
        sda_low();
    } else {
        sda_high();
    }
    SoftI2C_DelayUs(SOFT_I2C_HALF_PERIOD_US);
    if (!scl_release_and_wait()) {
        return false;
    }
    SoftI2C_DelayUs(SOFT_I2C_HALF_PERIOD_US);
    scl_low();
    sda_high();

    *out_byte = byte;
    return true;
}

void SoftI2C_RecoverBus(void) {
    sda_high();
    for (uint8_t i = 0; i < 9U; i++) {
        scl_low();
        SoftI2C_DelayUs(SOFT_I2C_HALF_PERIOD_US);
        scl_high();
        SoftI2C_DelayUs(SOFT_I2C_HALF_PERIOD_US);
    }
    i2c_stop();
}

bool SoftI2C_WriteReg(uint8_t addr_8bit, uint8_t reg, const uint8_t *data, uint16_t len) {
    i2c_start();

    if (!i2c_write_byte(addr_8bit & 0xFEU)) {
        i2c_stop();
        return false;
    }
    if (!i2c_write_byte(reg)) {
        i2c_stop();
        return false;
    }
    for (uint16_t i = 0; i < len; i++) {
        if (!i2c_write_byte(data[i])) {
            i2c_stop();
            return false;
        }
    }

    i2c_stop();
    return true;
}

bool SoftI2C_ReadReg(uint8_t addr_8bit, uint8_t reg, uint8_t *data, uint16_t len) {
    if (len == 0U) {
        return false;
    }

    /* Phase 1: Write target register address */
    i2c_start();
    if (!i2c_write_byte(addr_8bit & 0xFEU)) {
        i2c_stop();
        return false;
    }
    if (!i2c_write_byte(reg)) {
        i2c_stop();
        return false;
    }

    /* Phase 2: Repeated START + Read bytes */
    i2c_start();
    if (!i2c_write_byte(addr_8bit | 0x01U)) {
        i2c_stop();
        return false;
    }
    for (uint16_t i = 0; i < len; i++) {
        bool send_ack = (i < (len - 1U));
        if (!i2c_read_byte(&data[i], send_ack)) {
            i2c_stop();
            return false;
        }
    }

    i2c_stop();
    return true;
}

