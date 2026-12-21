/*
 * Minimal polled driver for the CH32V307 internal 10BASE-T Ethernet PHY + MAC.
 *
 * Based on the WCH CH32V307 MAC_RAW example (eth_driver_10M.c): 60 MHz ETH
 * clock from PLL3 (HSE 8 MHz -> /2 -> *15), internal 10M PHY enabled through
 * EXTEN_ETH_10M_EN, DMA descriptor chains in SRAM, PHY address 1.
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ch32v30x.h"
#include "ch32v30x_eth.h"
#include "ch32v30x_rcc.h"
#include "debug.h"

#include "eth10.h"

/* Chain-mode descriptor pointers maintained by the WCH ETH SPL. */
extern ETH_DMADESCTypeDef *DMARxDescToGet;
extern ETH_DMADESCTypeDef *DMATxDescToSet;

#define ETH10_PHY_ADDRESS        1u
#define ETH10_RX_DESC_COUNT      6u
#define ETH10_TX_DESC_COUNT      4u
#define ETH10_MAX_FRAME          1514u
#define ETH10_MIN_TX_FRAME       60u

/* Internal 10M PHY MDIX control register (page/reg 0x1E). */
#define ETH10_PHY_MDIX_AUTO      (2u << 2)

static ETH_DMADESCTypeDef s_rx_desc[ETH10_RX_DESC_COUNT]
    __attribute__((aligned(4)));
static ETH_DMADESCTypeDef s_tx_desc[ETH10_TX_DESC_COUNT]
    __attribute__((aligned(4)));
static uint8_t s_rx_buf[ETH10_RX_DESC_COUNT * ETH_MAX_PACKET_SIZE]
    __attribute__((aligned(4)));
static uint8_t s_tx_buf[ETH10_TX_DESC_COUNT * ETH_MAX_PACKET_SIZE]
    __attribute__((aligned(4)));

static uint8_t s_inited;
static uint8_t s_link_up;
static uint8_t s_pn_detect;

static void eth10_mii_delay(void)
{
    Delay_Us(10);
}

static void eth10_clock_init(void)
{
    uint16_t timeout = 1000u;

    RCC_PLL3Cmd(DISABLE);
    RCC_PREDIV2Config(RCC_PREDIV2_Div2);      /* HSE 8 MHz / 2 = 4 MHz */
    RCC_PLL3Config(RCC_PLL3Mul_15);           /* 4 MHz * 15 = 60 MHz */
    RCC_PLL3Cmd(ENABLE);
    do {
        eth10_mii_delay();
        if (--timeout == 0u) {
            break;
        }
    } while (RESET == RCC_GetFlagStatus(RCC_FLAG_PLL3RDY));
}

static void eth10_reset_counters(void)
{
    uint16_t timeout = 1000u;

    ETH->MMCCR |= ETH_MMCCR_CR;
    do {
        eth10_mii_delay();
        if (--timeout == 0u) {
            break;
        }
    } while (ETH->MMCCR & ETH_MMCCR_CR);
}

static void eth10_mac_config(const uint8_t mac[6])
{
    uint16_t timeout = 10000u;

    RCC_AHBPeriphClockCmd(RCC_AHBPeriph_ETH_MAC | RCC_AHBPeriph_ETH_MAC_Tx |
                          RCC_AHBPeriph_ETH_MAC_Rx, ENABLE);
    eth10_clock_init();

    /* Enable the internal 10BASE-T PHY (shared with USBHS PHY EXTEN). */
    EXTEN->EXTEN_CTR |= EXTEN_ETH_10M_EN;

    /* Reset Ethernet MAC/DMA on AHB and by software. */
    ETH_DeInit();
    ETH_SoftwareReset();
    do {
        eth10_mii_delay();
        if (--timeout == 0u) {
            break;
        }
    } while (ETH->DMABMR & ETH_DMABMR_SR);

    ETH->MACMIIAR = (uint32_t)ETH_MACMIIAR_CR_Div42;

    /* MAC configuration as in the WCH 10M internal PHY example. */
    ETH->MACCR = (uint32_t)(ETH_Watchdog_Enable |
                            ETH_Jabber_Enable |
                            ETH_InterFrameGap_96Bit |
                            ETH_ChecksumOffload_Disable |
                            ETH_AutomaticPadCRCStrip_Disable |
                            ETH_LoopbackMode_Disable |
                            ETH_Internal_Pull_Up_Res_Enable |
                            (1u << 9));
    ETH->MACFFR = (uint32_t)(ETH_ReceiveAll_Disable |
                             ETH_SourceAddrFilter_Disable |
                             ETH_PassControlFrames_BlockAll |
                             ETH_BroadcastFramesReception_Enable |
                             ETH_DestinationAddrFilter_Normal |
                             ETH_PromiscuousMode_Disable |
                             ETH_MulticastFramesFilter_Perfect |
                             ETH_UnicastFramesFilter_Perfect);
    ETH->MACHTHR = 0u;
    ETH->MACHTLR = 0u;
    ETH->MACFCR = 0u;
    ETH->MACVLANTR = 0u;
    ETH->DMAOMR = (uint32_t)(ETH_DropTCPIPChecksumErrorFrame_Enable |
                             ETH_TransmitStoreForward_Enable |
                             ETH_ForwardErrorFrames_Enable |
                             ETH_ForwardUndersizedGoodFrames_Enable);

    ETH->MACA0HR = ((uint32_t)mac[5] << 8) | (uint32_t)mac[4];
    ETH->MACA0LR = (uint32_t)mac[0] |
                   ((uint32_t)mac[1] << 8) |
                   ((uint32_t)mac[2] << 16) |
                   ((uint32_t)mac[3] << 24);

    ETH->MMCTIMR = ETH_MMCTIMR_TGFM;
    ETH->MMCRIMR = ETH_MMCRIMR_RGUFM | ETH_MMCRIMR_RFCEM;
    ETH->DMAIER = 0u; /* polled mode, no Ethernet interrupts */

    /* Reset the PHY and enable automatic MDI/MDIX crossover. */
    (void)ETH_WritePHYRegister(ETH10_PHY_ADDRESS, PHY_BCR, PHY_Reset);
    Delay_Ms(2);
    (void)ETH_WritePHYRegister(ETH10_PHY_ADDRESS, PHY_MDIX,
                               ETH10_PHY_MDIX_AUTO);

    ETH_DMATxDescChainInit(s_tx_desc, s_tx_buf, ETH10_TX_DESC_COUNT);
    ETH_DMARxDescChainInit(s_rx_desc, s_rx_buf, ETH10_RX_DESC_COUNT);
    ETH->DMARPDR = 0u;
    ETH->DMATPDR = 0u;
}

void eth10_init(const uint8_t mac[6])
{
    s_inited = 0u;
    s_link_up = 0u;
    s_pn_detect = 0u;
    if (mac == NULL) {
        return;
    }
    eth10_mac_config(mac);
    s_inited = 1u;
}

static void eth10_link_up_cfg(void)
{
    uint16_t phy_bcr;
    uint16_t phy_stat;

    /* 10 Mbit/s; full duplex when auto-negotiation reports it. */
    ETH->MACCR &= ~(ETH_Speed_100M | ETH_Speed_1000M | ETH_Mode_FullDuplex);
    phy_bcr = ETH_ReadPHYRegister(ETH10_PHY_ADDRESS, PHY_BCR);
    if ((phy_bcr & PHY_AutoNegotiation) != 0u) {
        phy_stat = ETH_ReadPHYRegister(ETH10_PHY_ADDRESS, PHY_STATUS);
        if ((phy_stat & (1u << 2)) != 0u) {
            ETH->MACCR |= ETH_Mode_FullDuplex;
        } else {
            uint16_t anlpar = ETH_ReadPHYRegister(ETH10_PHY_ADDRESS, PHY_ANLPAR);
            if ((anlpar & 0x1Fu) != 0x01u) {
                ETH->MACCR |= ETH_Mode_FullDuplex;
            }
        }
    }

    /* The dongle forwards every frame to the host: accept all. */
    ETH->MACFFR |= (ETH_ReceiveAll_Enable | ETH_PromiscuousMode_Enable);

    eth10_reset_counters();
    ETH_Start();
    s_link_up = 1u;
    s_pn_detect = 1u;
}

/*
 * Internal 10BASE-T PHY may receive frames with CRC errors when the twisted
 * pair polarity is inverted. The WCH 10M driver handles this by toggling the
 * PN polarity bit in the PHY MDIX register while no good frames are seen but
 * CRC errors accumulate (WCHNET_PhyPNProcess).
 */
static void eth10_pn_polarity_poll(void)
{
    uint16_t mdix;

    if (s_link_up == 0u || s_pn_detect == 0u) {
        return;
    }
    if (ETH->MMCRGUFCR != 0u) {
        /* Good unicast frames are being received: polarity is correct. */
        s_pn_detect = 0u;
        return;
    }
    if (ETH->MMCRFCECR < 3u) {
        return;
    }
    mdix = ETH_ReadPHYRegister(ETH10_PHY_ADDRESS, PHY_MDIX);
    if ((mdix & (1u << 2)) != 0u) {
        mdix &= (uint16_t)~(3u << 2);
    } else {
        mdix |= (1u << 2);
    }
    (void)ETH_WritePHYRegister(ETH10_PHY_ADDRESS, PHY_MDIX, mdix);
    eth10_reset_counters();
}

void eth10_poll(void)
{
    uint16_t bmsr;
    uint8_t linked;

    if (s_inited == 0u) {
        return;
    }
    bmsr = ETH_ReadPHYRegister(ETH10_PHY_ADDRESS, PHY_BMSR);
    if (bmsr == (uint16_t)ETH_ERROR) {
        return;
    }
    linked = ((bmsr & PHY_Linked_Status) != 0u) ? 1u : 0u;
    if (linked != 0u && s_link_up == 0u) {
        eth10_link_up_cfg();
    } else if (linked == 0u && s_link_up != 0u) {
        s_link_up = 0u;
    }
    eth10_pn_polarity_poll();
}

bool eth10_link_up(void)
{
    return s_link_up != 0u;
}

uint32_t eth10_rx(uint8_t *buf)
{
    uint32_t status;
    uint32_t len = 0u;
    uint32_t ctrl;
    uint32_t ok = 0u;

    if (s_inited == 0u || s_link_up == 0u || buf == NULL) {
        return 0u;
    }
    if ((DMARxDescToGet->Status & ETH_DMARxDesc_OWN) != 0u) {
        return 0u;
    }
    status = DMARxDescToGet->Status;
    ctrl = DMARxDescToGet->ControlBufferSize;
    if (((status & ETH_DMARxDesc_ES) == 0u) &&
        ((status & ETH_DMARxDesc_LS) != 0u) &&
        ((status & ETH_DMARxDesc_FS) != 0u)) {
        len = ((status & ETH_DMARxDesc_FL) >> 16);
        if (len >= 4u) {
            len -= 4u; /* strip FCS */
        } else {
            len = 0u;
        }
        if (len >= 14u && len <= ETH10_MAX_FRAME) {
            memcpy(buf, (const void *)DMARxDescToGet->Buffer1Addr, len);
            ok = 1u;
        }
    }
    DMARxDescToGet->Status = ETH_DMARxDesc_OWN;
    if ((ETH->DMASR & ETH_DMASR_RBUS) != 0u) {
        ETH->DMASR = ETH_DMASR_RBUS;
        ETH->DMARPDR = 0u;
    }
    if ((ctrl & ETH_DMARxDesc_RCH) != 0u) {
        DMARxDescToGet = (ETH_DMADESCTypeDef *)DMARxDescToGet->Buffer2NextDescAddr;
    } else if ((ctrl & ETH_DMARxDesc_RER) != 0u) {
        DMARxDescToGet = (ETH_DMADESCTypeDef *)ETH->DMARDLAR;
    } else {
        DMARxDescToGet = (ETH_DMADESCTypeDef *)((uint32_t)DMARxDescToGet + 0x10u +
                         ((ETH->DMABMR & ETH_DMABMR_DSL) >> 2));
    }
    return ok ? len : 0u;
}

bool eth10_tx(const uint8_t *frame, uint16_t len)
{
    uint8_t pad[ETH10_MIN_TX_FRAME];

    if (s_inited == 0u || s_link_up == 0u || frame == NULL) {
        return false;
    }
    if (len < 14u || len > ETH10_MAX_FRAME) {
        return false;
    }
    if (len < ETH10_MIN_TX_FRAME) {
        memset(pad, 0, sizeof(pad));
        memcpy(pad, frame, len);
        return ETH_HandleTxPkt(pad, ETH10_MIN_TX_FRAME) == ETH_SUCCESS;
    }
    return ETH_HandleTxPkt((uint8_t *)(uintptr_t)frame, len) == ETH_SUCCESS;
}
