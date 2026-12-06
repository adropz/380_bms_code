/*
 * can_bms.c
 *
 *  Created on: 2026年11月24日
 *      Author: shaoj
 */


#include "can_bms.h"

static FDCAN_HandleTypeDef *s_hfdcan = NULL;

static bool can_send_frame(uint32_t std_id, uint8_t payload[8]) {
    if (s_hfdcan == NULL) {
        return false;
    }

    /* Auto-recover if the CAN controller entered Bus-Off (e.g., bus unplugged/shorted) */
    FDCAN_ProtocolStatusTypeDef proto = {0};
    if (HAL_FDCAN_GetProtocolStatus(s_hfdcan, &proto) == HAL_OK) {
        if (proto.BusOff != 0U) {
            (void)HAL_FDCAN_Start(s_hfdcan);
            return false;
        }
    }

    /* Avoid blocking if no peer is ACKing frames on the bus */
    if (HAL_FDCAN_GetTxFifoFreeLevel(s_hfdcan) == 0U) {
        return false;
    }

    FDCAN_TxHeaderTypeDef hdr = {0};
    hdr.Identifier          = std_id;
    hdr.IdType              = FDCAN_STANDARD_ID;
    hdr.TxFrameType         = FDCAN_DATA_FRAME;
    hdr.DataLength          = FDCAN_DLC_BYTES_8;
    hdr.ErrorStateIndicator = FDCAN_ESI_ACTIVE;
    hdr.BitRateSwitch       = FDCAN_BRS_OFF;
    hdr.FDFormat            = FDCAN_CLASSIC_CAN;
    hdr.TxEventFifoControl  = FDCAN_NO_TX_EVENTS;
    hdr.MessageMarker       = 0U;

    return (HAL_FDCAN_AddMessageToTxFifoQ(s_hfdcan, &hdr, payload) == HAL_OK);
}

bool CAN_BMS_Init(FDCAN_HandleTypeDef *hfdcan) {
    if (hfdcan == NULL) {
        return false;
    }
    s_hfdcan = hfdcan;

    /* Reject incoming frames for now so RX FIFOs never overflow */
    if (HAL_FDCAN_ConfigGlobalFilter(s_hfdcan,
                                     FDCAN_REJECT,
                                     FDCAN_REJECT,
                                     FDCAN_FILTER_REMOTE,
                                     FDCAN_FILTER_REMOTE) != HAL_OK) {
        return false;
    }

    return (HAL_FDCAN_Start(s_hfdcan) == HAL_OK);
}

bool CAN_BMS_SendTelemetry(const BQ76952_Data_t *data, const BMS_Soc_t *soc) {
    if (data == NULL) {
        return false;
    }

    uint8_t f0[8];
    uint8_t f1[8];
    uint8_t f2[8];

    /* Frame 0x100: Cell 1..4 voltages in mV (uint16 little-endian) */
    for (uint8_t i = 0U; i < 4U; i++) {
        f0[i * 2U]      = (uint8_t)(data->cell_mv[i] & 0xFFU);
        f0[i * 2U + 1U] = (uint8_t)((data->cell_mv[i] >> 8) & 0xFFU);
    }

    /* Frame 0x101: Stack voltage (10 mV), Current (mA), FETs, Faults, Balance, Die Temp */
    uint16_t cur_u16 = (uint16_t)data->current_ma;
    f1[0] = (uint8_t)(data->stack_10mv & 0xFFU);
    f1[1] = (uint8_t)((data->stack_10mv >> 8) & 0xFFU);
    f1[2] = (uint8_t)(cur_u16 & 0xFFU);
    f1[3] = (uint8_t)((cur_u16 >> 8) & 0xFFU);
    f1[4] = data->fet_status;
    f1[5] = data->safety_status_a;
    f1[6] = data->bal_mask;
    f1[7] = (uint8_t)data->temp_c;

    /* Frame 0x102: Hybrid SoC (0.1%), MCU Coulomb SoC (0.1%), TS1..TS3 (int8 C), Flags */
    uint16_t soc_ic  = (soc != NULL && soc->valid) ? soc->soc_ic_deci_pct  : BMS_SOC_INVALID;
    uint16_t soc_mcu = (soc != NULL && soc->valid) ? soc->soc_mcu_deci_pct : BMS_SOC_INVALID;
    uint8_t  flags   = 0U;
    if (soc != NULL && soc->valid) {
        flags |= (1U << 0);
        if (soc->ocv_sync_active) {
            flags |= (1U << 1);
        }
    }
    flags |= (uint8_t)((data->ext_temp_valid & 0x07U) << 2);

    f2[0] = (uint8_t)(soc_ic & 0xFFU);
    f2[1] = (uint8_t)((soc_ic >> 8) & 0xFFU);
    f2[2] = (uint8_t)(soc_mcu & 0xFFU);
    f2[3] = (uint8_t)((soc_mcu >> 8) & 0xFFU);
    f2[4] = (uint8_t)((data->ext_temp_valid & (1U << 0)) ? data->ext_temp_c[0] : BQ_TEMP_INVALID_C);
    f2[5] = (uint8_t)((data->ext_temp_valid & (1U << 1)) ? data->ext_temp_c[1] : BQ_TEMP_INVALID_C);
    f2[6] = (uint8_t)((data->ext_temp_valid & (1U << 2)) ? data->ext_temp_c[2] : BQ_TEMP_INVALID_C);
    f2[7] = flags;

    bool ok0 = can_send_frame(CAN_ID_CELL_VOLTAGES, f0);
    bool ok1 = can_send_frame(CAN_ID_PACK_STATUS, f1);
    bool ok2 = can_send_frame(CAN_ID_SOC_TEMPS, f2);
    return (ok0 && ok1 && ok2);
}
