#include "bq76952.h"
#include <string.h>

/* Pointer to the STM32 HAL I2C3 handle (&hi2c3) stored during BQ76952_Init4S() */
static I2C_HandleTypeDef *s_hi2c = NULL;

/* --- Direct Command Registers (1-byte register addresses) --- */
#define CMD_SAFETY_STATUS_A     0x03U
#define CMD_CELL1_VOLTAGE       0x14U
#define CMD_CELL2_VOLTAGE       0x16U
#define CMD_CELL3_VOLTAGE       0x18U
#define CMD_CELL16_VOLTAGE      0x32U
#define CMD_STACK_VOLTAGE       0x34U
#define CMD_CC2_CURRENT         0x3AU
#define CMD_SUBCMD_LOW          0x3EU
#define CMD_TRANSFER_BUF        0x40U
#define CMD_CHECKSUM            0x60U
#define CMD_INT_TEMP            0x68U
#define CMD_TS1_TEMP            0x70U
#define CMD_TS2_TEMP            0x72U
#define CMD_TS3_TEMP            0x74U
#define CMD_FET_STATUS          0x7FU

/* --- Subcommands (2-byte little-endian codes written to 0x3E/0x3F) --- */
#define SUBCMD_DEVICE_NUMBER    0x0001U
#define SUBCMD_FET_ENABLE       0x0022U
#define SUBCMD_DASTATUS6        0x0076U
#define SUBCMD_RESET_PASSQ      0x0082U
#define SUBCMD_CB_ACTIVE_CELLS  0x0083U
#define SUBCMD_SET_CFGUPDATE    0x0090U
#define SUBCMD_EXIT_CFGUPDATE   0x0092U
#define SUBCMD_ALL_FETS_OFF     0x0095U
#define SUBCMD_ALL_FETS_ON      0x0096U

/* Empirical current calibration factor (scales CC_Gain and Capacity_Gain) */
#define BQ_CURRENT_CAL_SCALE    0.8115f

/* --- Data Memory (RAM) Addresses (programmed inside CONFIG_UPDATE mode) --- */
#define DM_CC_GAIN              0x91A8U  /* F4: 7.4768 / Rsense_mOhm */
#define DM_CAPACITY_GAIN        0x91ACU  /* F4: CC_Gain * 298261.6178 */
#define DM_REG12_CONFIG         0x9236U  /* H1 */
#define DM_REG0_CONFIG          0x9237U  /* H1 */
#define DM_ENABLED_PROT_A       0x9261U  /* H1 */
#define DM_ENABLED_PROT_B       0x9262U  /* H1 */
#define DM_CUV_THRESHOLD        0x9275U  /* U1: 50.6 mV/LSB */
#define DM_CUV_DELAY            0x9276U  /* U2: 3.3 ms/LSB */
#define DM_COV_THRESHOLD        0x9278U  /* U1: 50.6 mV/LSB */
#define DM_COV_DELAY            0x9279U  /* U2: 3.3 ms/LSB */
#define DM_OCC_THRESHOLD        0x9280U  /* U1: 2 mV/LSB */
#define DM_OCD1_THRESHOLD       0x9282U  /* U1: 2 mV/LSB */
#define DM_SCD_THRESHOLD        0x9286U  /* U1: 0=10mV, 1=20mV, 2=40mV */
#define DM_SCD_DELAY            0x9287U  /* U1: 15 us/LSB */
#define DM_TS1_CONFIG           0x92FDU  /* H1 */
#define DM_TS2_CONFIG           0x92FEU  /* H1 */
#define DM_TS3_CONFIG           0x92FFU  /* H1 */
#define DM_VCELL_MODE           0x9304U  /* H2 */
#define DM_FET_OPTIONS          0x9308U  /* H1 */
#define DM_CHG_PUMP_CTRL        0x9309U  /* H1 */
#define DM_BALANCING_CONFIG     0x9335U  /* H1 */
#define DM_CB_MAX_CELLS         0x933AU  /* U1 */
#define DM_CB_MIN_CELL_V_CHG    0x933BU  /* I2: mV */
#define DM_CB_MIN_DELTA_CHG     0x933DU  /* U1: mV */
#define DM_CB_STOP_DELTA_CHG    0x933EU  /* U1: mV */
#define DM_CB_MIN_CELL_V_RLX    0x933FU  /* I2: mV */
#define DM_CB_MIN_DELTA_RLX     0x9341U  /* U1: mV */
#define DM_CB_STOP_DELTA_RLX    0x9342U  /* U1: mV */
#define DM_MFG_STATUS_INIT      0x9343U  /* H2 */

/* ============================================================================
 * LOW-LEVEL HAL I2C3 PROTOCOL HELPERS
 * ============================================================================ */

/* BQ76952 RAM write checksum: bitwise NOT of the 8-bit sum of address + data bytes */
static uint8_t bq_checksum(const uint8_t *buf, uint8_t len) {
    uint8_t sum = 0U;
    for (uint8_t i = 0U; i < len; i++) {
        sum = (uint8_t)(sum + buf[i]);
    }
    return (uint8_t)(~sum);
}

/* Writes 'len' bytes starting at 8-bit register 'reg' over hardware I2C3 */
static bool bq_i2c_write(uint8_t reg, const uint8_t *data, uint16_t len) {
    if (s_hi2c == NULL || data == NULL || len == 0U) {
        return false;
    }
    HAL_StatusTypeDef st = HAL_I2C_Mem_Write(s_hi2c,
                                             BQ76952_I2C_ADDR,
                                             (uint16_t)reg,
                                             I2C_MEMADD_SIZE_8BIT,
                                             (uint8_t *)data,
                                             len,
                                             BQ76952_I2C_TIMEOUT_MS);
    return (st == HAL_OK);
}

/* Reads 'len' bytes starting at 8-bit register 'reg' over hardware I2C3 (with Repeated START) */
static bool bq_i2c_read(uint8_t reg, uint8_t *data, uint16_t len) {
    if (s_hi2c == NULL || data == NULL || len == 0U) {
        return false;
    }
    HAL_StatusTypeDef st = HAL_I2C_Mem_Read(s_hi2c,
                                            BQ76952_I2C_ADDR,
                                            (uint16_t)reg,
                                            I2C_MEMADD_SIZE_8BIT,
                                            data,
                                            len,
                                            BQ76952_I2C_TIMEOUT_MS);
    return (st == HAL_OK);
}

static bool bq_read_u8(uint8_t reg, uint8_t *val) {
    return bq_i2c_read(reg, val, 1U);
}

static bool bq_read_u16(uint8_t reg, uint16_t *val) {
    uint8_t buf[2];
    if (!bq_i2c_read(reg, buf, 2U)) {
        return false;
    }
    /* BQ76952 returns all multi-byte values in little-endian (LSB first) */
    *val = (uint16_t)((uint16_t)buf[0] | ((uint16_t)buf[1] << 8));
    return true;
}

/* Sends a 16-bit subcommand to 0x3E/0x3F and waits 2 ms for internal execution */
static bool bq_send_subcmd(uint16_t subcmd) {
    uint8_t buf[2];
    buf[0] = (uint8_t)(subcmd & 0xFFU);
    buf[1] = (uint8_t)((subcmd >> 8) & 0xFFU);
    if (!bq_i2c_write(CMD_SUBCMD_LOW, buf, 2U)) {
        return false;
    }
    HAL_Delay(2);
    return true;
}

/* Sends a subcommand, then reads 'rx_len' response bytes from transfer buffer 0x40 */
static bool bq_read_subcmd(uint16_t subcmd, uint8_t *rx_buf, uint8_t rx_len) {
    if (!bq_send_subcmd(subcmd)) {
        return false;
    }
    return bq_i2c_read(CMD_TRANSFER_BUF, rx_buf, rx_len);
}

/*
 * Writes 1..4 bytes to a BQ76952 Data Memory (RAM) register:
 *   1. Write [addr_lo, addr_hi, data...] to 0x3E
 *   2. Write [checksum, total_length] to 0x60/0x61 to commit the value
 */
static bool bq_write_ram_bytes(uint16_t dm_addr, const uint8_t *data, uint8_t len) {
    if (len == 0U || len > 4U) {
        return false;
    }

    uint8_t tx[6];
    tx[0] = (uint8_t)(dm_addr & 0xFFU);
    tx[1] = (uint8_t)((dm_addr >> 8) & 0xFFU);
    memcpy(&tx[2], data, len);

    if (!bq_i2c_write(CMD_SUBCMD_LOW, tx, (uint16_t)(len + 2U))) {
        return false;
    }

    uint8_t chk_len[2];
    chk_len[0] = bq_checksum(tx, (uint8_t)(len + 2U));
    chk_len[1] = (uint8_t)(len + 4U); /* 2 addr + len data + 1 checksum + 1 length */

    if (!bq_i2c_write(CMD_CHECKSUM, chk_len, 2U)) {
        return false;
    }

    HAL_Delay(2);
    return true;
}

static bool bq_write_ram_u8(uint16_t dm_addr, uint8_t val) {
    return bq_write_ram_bytes(dm_addr, &val, 1U);
}

static bool bq_write_ram_u16(uint16_t dm_addr, uint16_t val) {
    uint8_t buf[2];
    buf[0] = (uint8_t)(val & 0xFFU);
    buf[1] = (uint8_t)((val >> 8) & 0xFFU);
    return bq_write_ram_bytes(dm_addr, buf, 2U);
}

static bool bq_write_ram_float(uint16_t dm_addr, float val) {
    uint8_t buf[4];
    /* Both STM32G4 (ARM Cortex-M4) and BQ76952 use IEEE-754 little-endian floats */
    memcpy(buf, &val, 4U);
    return bq_write_ram_bytes(dm_addr, buf, 4U);
}

/* ============================================================================
 * PUBLIC API
 * ============================================================================ */

void BQ76952_RecoverBus(void) {
    if (s_hi2c == NULL) {
        return;
    }
    /* Re-initializing the HAL peripheral clears stuck BUSY/ARLO/BERR flags */
    (void)HAL_I2C_DeInit(s_hi2c);
    HAL_Delay(2);
    (void)HAL_I2C_Init(s_hi2c);
}

bool BQ76952_ReadDeviceID(uint16_t *dev_id) {
    uint8_t buf[2];
    if (!bq_read_subcmd(SUBCMD_DEVICE_NUMBER, buf, 2U)) {
        return false;
    }
    *dev_id = (uint16_t)((uint16_t)buf[0] | ((uint16_t)buf[1] << 8));
    return true;
}

bool BQ76952_Init4S(I2C_HandleTypeDef *hi2c) {
    if (hi2c == NULL) {
        return false;
    }
    s_hi2c = hi2c;

    /* 1. Quick ping: check if the BQ76952 ACKs at address 0x10 (up to 3 tries) */
    if (HAL_I2C_IsDeviceReady(s_hi2c, BQ76952_I2C_ADDR, 3U, BQ76952_I2C_TIMEOUT_MS) != HAL_OK) {
        BQ76952_RecoverBus();
        return false;
    }

    /* 2. Confirm the chip identifies itself as 0x7695 */
    uint16_t dev_id = 0U;
    if (!BQ76952_ReadDeviceID(&dev_id) || (dev_id != BQ76952_EXPECTED_DEV_ID)) {
        return false;
    }

    /* 3. Enter CONFIG_UPDATE mode to program RAM configuration safely */
    if (!bq_send_subcmd(SUBCMD_SET_CFGUPDATE)) {
        return false;
    }
    HAL_Delay(10);

    bool ok = true;

    /* Disable internal REG0/REG1/REG2 LDOs (Q3 unpopulated; U4/external buck provides +3V3) */
    ok &= bq_write_ram_u8(DM_REG0_CONFIG, 0x00U);
    ok &= bq_write_ram_u8(DM_REG12_CONFIG, 0x00U);

    /* Enable 4S cells: VC1 (bit 0), VC2 (bit 1), VC3 (bit 2), and VC16 (bit 15) */
    ok &= bq_write_ram_u16(DM_VCELL_MODE, 0x8007U);

    /* Calibrate coulomb counter for R3 = 4.0 mOhm shunt with empirical 0.8115x scale */
    const float cc_gain  = (7.4768f / 4.0f) * BQ_CURRENT_CAL_SCALE; /* 1.516856 */
    const float cap_gain = cc_gain * 298261.6178f;                  /* 452419.9 */
    ok &= bq_write_ram_float(DM_CC_GAIN, cc_gain);
    ok &= bq_write_ram_float(DM_CAPACITY_GAIN, cap_gain);

    /*
     * Enable external Semitec 103AT-2 (4316-103AT-2-ND) 10 kOhm NTCs on P3 (TS1..TS3):
     *   0x0B = 18 kOhm internal pull-up + built-in 18K (103AT) temp model + reporting only
     *   (Does NOT trigger hardware OT/UT protections yet; switch to 0x07/0x0F once verified.)
     */
    ok &= bq_write_ram_u8(DM_TS1_CONFIG, 0x0BU);
    ok &= bq_write_ram_u8(DM_TS2_CONFIG, 0x0BU);
    ok &= bq_write_ram_u8(DM_TS3_CONFIG, 0x0BU);

    /* 18650 Li-Ion voltage protections */
    ok &= bq_write_ram_u8(DM_CUV_THRESHOLD, 59U);    /* 59 * 50.6 mV = 2.985 V */
    ok &= bq_write_ram_u16(DM_CUV_DELAY, 303U);      /* ~1.0 s */
    ok &= bq_write_ram_u8(DM_COV_THRESHOLD, 83U);    /* 83 * 50.6 mV = 4.200 V */
    ok &= bq_write_ram_u16(DM_COV_DELAY, 303U);      /* ~1.0 s */

    /* Current protections scaled for R3 = 4 mOhm (0.25 W shunt limit <= 5 A continuous) */
    ok &= bq_write_ram_u8(DM_OCC_THRESHOLD, 4U);     /* 8 mV / 4 mOhm = 2.0 A charge */
    ok &= bq_write_ram_u8(DM_OCD1_THRESHOLD, 10U);   /* 20 mV / 4 mOhm = 5.0 A discharge */
    ok &= bq_write_ram_u8(DM_SCD_THRESHOLD, 2U);     /* 40 mV / 4 mOhm = 10.0 A short-circuit */
    ok &= bq_write_ram_u8(DM_SCD_DELAY, 7U);         /* ~90 us */

    /* Enable SCD, OCD1, OCC, COV, CUV (0xBC) and Internal Over-Temp OTINT (0x40) */
    ok &= bq_write_ram_u8(DM_ENABLED_PROT_A, 0xBCU);
    ok &= bq_write_ram_u8(DM_ENABLED_PROT_B, 0x40U);

    /* Autonomous passive cell balancing in Charge + Relax (max 1 cell at a time) */
    ok &= bq_write_ram_u8(DM_BALANCING_CONFIG, 0x03U);
    ok &= bq_write_ram_u8(DM_CB_MAX_CELLS, 1U);
    ok &= bq_write_ram_u16(DM_CB_MIN_CELL_V_CHG, 3800U);
    ok &= bq_write_ram_u8(DM_CB_MIN_DELTA_CHG, 20U);
    ok &= bq_write_ram_u8(DM_CB_STOP_DELTA_CHG, 10U);
    ok &= bq_write_ram_u16(DM_CB_MIN_CELL_V_RLX, 3800U);
    ok &= bq_write_ram_u8(DM_CB_MIN_DELTA_RLX, 20U);
    ok &= bq_write_ram_u8(DM_CB_STOP_DELTA_RLX, 10U);

    /* FET control: series FETs, 11 V charge pump enabled, autonomous FET_EN enabled */
    ok &= bq_write_ram_u8(DM_FET_OPTIONS, 0x0DU);
    ok &= bq_write_ram_u8(DM_CHG_PUMP_CTRL, 0x01U);
    ok &= bq_write_ram_u16(DM_MFG_STATUS_INIT, 0x0010U);

    /* 4. Exit CONFIG_UPDATE mode so new settings take effect */
    ok &= bq_send_subcmd(SUBCMD_EXIT_CFGUPDATE);
    HAL_Delay(10);

    /* 5. Reset hardware passed-charge integrator (DASTATUS6) to a clean zero baseline */
    ok &= bq_send_subcmd(SUBCMD_RESET_PASSQ);

    /* 6. Turn on CHG/DSG FETs under autonomous hardware protection */
    ok &= bq_send_subcmd(SUBCMD_ALL_FETS_ON);

    return ok;
}

bool BQ76952_ResetPassQ(void) {
    return bq_send_subcmd(SUBCMD_RESET_PASSQ);
}

bool BQ76952_SetAllFetsOn(void) {
    return bq_send_subcmd(SUBCMD_ALL_FETS_ON);
}

bool BQ76952_SetAllFetsOff(void) {
    return bq_send_subcmd(SUBCMD_ALL_FETS_OFF);
}

bool BQ76952_ReadAll(BQ76952_Data_t *out) {
    if (out == NULL) {
        return false;
    }

    uint16_t raw_u16 = 0U;
    uint8_t  cb_buf[2] = {0U, 0U};
    uint8_t  da6_buf[12] = {0U};

    /* Read our 4 active cells: VC1, VC2, VC3, and VC16 */
    if (!bq_read_u16(CMD_CELL1_VOLTAGE,  &out->cell_mv[0])) return false;
    if (!bq_read_u16(CMD_CELL2_VOLTAGE,  &out->cell_mv[1])) return false;
    if (!bq_read_u16(CMD_CELL3_VOLTAGE,  &out->cell_mv[2])) return false;
    if (!bq_read_u16(CMD_CELL16_VOLTAGE, &out->cell_mv[3])) return false;

    /* Stack voltage in 10 mV units and signed CC2 pack current in mA */
    if (!bq_read_u16(CMD_STACK_VOLTAGE, &out->stack_10mv)) return false;

    if (!bq_read_u16(CMD_CC2_CURRENT, &raw_u16)) return false;
    out->current_ma = (int16_t)raw_u16;

    /* Internal temperature is reported in 0.1 Kelvin -> convert to 0.1 C and whole C */
    if (!bq_read_u16(CMD_INT_TEMP, &raw_u16)) return false;
    int32_t deci_c = (int32_t)raw_u16 - 2732;
    out->temp_deci_c = (int16_t)deci_c;
    out->temp_c      = (int8_t)((deci_c >= 0) ? ((deci_c + 5) / 10) : ((deci_c - 5) / 10));

    /* External thermistors TS1..TS3 (P3 header) in 0.1 K -> 0.1 C with open-pin check */
    static const uint8_t ts_cmds[3] = { CMD_TS1_TEMP, CMD_TS2_TEMP, CMD_TS3_TEMP };
    out->ext_temp_valid = 0U;
    for (uint8_t i = 0U; i < 3U; i++) {
        if (!bq_read_u16(ts_cmds[i], &raw_u16)) return false;
        int32_t ts_dc = (int32_t)raw_u16 - 2732;
        if (ts_dc >= (int32_t)BQ_EXT_TEMP_MIN_DECI_C &&
            ts_dc <= (int32_t)BQ_EXT_TEMP_MAX_DECI_C) {
            out->ext_temp_deci_c[i] = (int16_t)ts_dc;
            int32_t whole = (ts_dc >= 0) ? ((ts_dc + 5) / 10) : ((ts_dc - 5) / 10);
            if (whole > 127)  whole = 127;
            if (whole < -127) whole = -127;
            out->ext_temp_c[i] = (int8_t)whole;
            out->ext_temp_valid |= (uint8_t)(1U << i);
        } else {
            out->ext_temp_deci_c[i] = BQ_TEMP_INVALID_DECI_C;
            out->ext_temp_c[i]      = BQ_TEMP_INVALID_C;
        }
    }

    /* Read MOSFET status and Safety Status A fault flags */
    if (!bq_read_u8(CMD_FET_STATUS, &out->fet_status)) return false;
    if (!bq_read_u8(CMD_SAFETY_STATUS_A, &out->safety_status_a)) return false;

    /* Read hardware accumulated passed charge from DASTATUS6 (0x0076) in mAh (USER_AMPS = 1 mA) */
    if (bq_read_subcmd(SUBCMD_DASTATUS6, da6_buf, 12U)) {
        int32_t acc_int = (int32_t)(
            ((uint32_t)da6_buf[0])        |
            ((uint32_t)da6_buf[1] << 8)   |
            ((uint32_t)da6_buf[2] << 16)  |
            ((uint32_t)da6_buf[3] << 24)
        );
        uint32_t acc_frac =
            ((uint32_t)da6_buf[4])        |
            ((uint32_t)da6_buf[5] << 8)   |
            ((uint32_t)da6_buf[6] << 16)  |
            ((uint32_t)da6_buf[7] << 24);
        uint32_t acc_time =
            ((uint32_t)da6_buf[8])        |
            ((uint32_t)da6_buf[9] << 8)   |
            ((uint32_t)da6_buf[10] << 16) |
            ((uint32_t)da6_buf[11] << 24);

        /* Q32.32 signed fixed-point in userAh (= mAh); RESET_PASSQ seeds frac to 0.5 mAh */
        out->passq_mah    = ((double)acc_int + ((double)acc_frac / 4294967296.0)) - 0.5;
        out->passq_time_s = acc_time;
        out->passq_valid  = true;
    } else {
        out->passq_valid = false;
    }

    /* Map 16-bit active balancing bitmask (VC1..VC3, VC16) into bits 0..3 */
    if (bq_read_subcmd(SUBCMD_CB_ACTIVE_CELLS, cb_buf, 2U)) {
        uint16_t raw_cb = (uint16_t)((uint16_t)cb_buf[0] | ((uint16_t)cb_buf[1] << 8));
        uint8_t mask4 = (uint8_t)(raw_cb & 0x07U); /* Cells 1..3 */
        if ((raw_cb & (1U << 15)) != 0U) {
            mask4 |= (1U << 3);                    /* Cell 4 (VC16) */
        }
        out->bal_mask = mask4;
    }

    return true;
}
