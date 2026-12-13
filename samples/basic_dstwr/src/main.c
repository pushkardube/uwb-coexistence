/* Three-message double-sided two-way ranging for two DWM3001CDKs.
 * See README.md for the COSIC and Krishna Defence source references. */
#include <errno.h>
#include <math.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/printk.h>

#include "deca_device_api.h"
#include "deca_probe_interface.h"
#include "dw3000_hw.h"
#include "port.h"

#define FRAME_MAGIC UINT32_C(0x33545744)
#define HEADER_BYTES 10u
#define TIMESTAMP_BYTES 5u
#define FINAL_BYTES (HEADER_BYTES + 3u * TIMESTAMP_BYTES)
#define TS_MASK ((UINT64_C(1) << 40) - 1u)
#define TICKS_PER_SECOND 63897600000.0
#define AIR_SPEED_M_S 299702547.0
#define REPLY_DELAY_DTU UINT64_C(159744000) /* 2,500 SI microseconds */
#define RX_TIMEOUT_UUS 50000u
#define MAX_INTERVAL_DTU UINT64_C(3194880000) /* 50 SI milliseconds */
#define RX_ERRORS (SYS_STATUS_ALL_RX_ERR | SYS_STATUS_ALL_RX_TO)
#define RX_CLEAR (SYS_STATUS_ALL_RX_GOOD | RX_ERRORS)

BUILD_ASSERT(DSTWR_ANT_DELAY >= 0 && DSTWR_ANT_DELAY <= UINT16_MAX,
             "Antenna delay must fit the radio register");
BUILD_ASSERT(DSTWR_RESPONDERS >= 1 && DSTWR_RESPONDERS <= UINT8_MAX, "Invalid responder count");
BUILD_ASSERT(DSTWR_RESPONDER_ID >= 1 && DSTWR_RESPONDER_ID <= UINT8_MAX, "Invalid responder ID");

enum message { POLL = 1, RESPONSE, FINAL };
enum result_code { OK = 0, RADIO_ERROR = -1, TIMEOUT = -2, BAD_FRAME = -3, BAD_INTERVAL = -4 };

static dwt_config_t config = {
    .chan = 9, .txPreambLength = DWT_PLEN_128, .rxPAC = DWT_PAC8,
    .txCode = 9, .rxCode = 9, .sfdType = DWT_SFD_DW_8,
    .dataRate = DWT_BR_6M8, .phrMode = DWT_PHRMODE_STD,
    .phrRate = DWT_PHRRATE_STD, .sfdTO = 129,
    .stsMode = DWT_STS_MODE_OFF, .stsLength = DWT_STS_LEN_64,
    .pdoaMode = DWT_PDOA_M0,
};

static uint8_t tx[FINAL_BYTES];
static uint8_t rx[FINAL_BYTES];
static uint32_t sequence;
static uint8_t peer = DSTWR_RESPONDER_ID;
static uint32_t last_status;

static uint64_t read_le40(const uint8_t *bytes)
{
    return ((uint64_t)bytes[4] << 32) | sys_get_le32(bytes);
}

#if DSTWR_INITIATOR
static void write_le40(uint8_t *bytes, uint64_t value)
{
    sys_put_le32((uint32_t)value, bytes);
    bytes[4] = (uint8_t)(value >> 32);
}
#endif

static uint64_t tx_timestamp(void)
{
    uint8_t bytes[TIMESTAMP_BYTES];
    dwt_readtxtimestamp(bytes);
    return read_le40(bytes);
}

static int wait_status(uint32_t event, uint32_t errors, unsigned timeout_ms)
{
    const int64_t deadline = k_uptime_get() + timeout_ms;
    do {
        last_status = dwt_readsysstatuslo();
        if (last_status & errors) {
            return last_status & SYS_STATUS_ALL_RX_TO ? TIMEOUT : RADIO_ERROR;
        }
        if (last_status & event) {
            return OK;
        }
        k_busy_wait(20);
    } while (k_uptime_get() < deadline);
    return TIMEOUT;
}

static int rx_timestamp(uint64_t *timestamp)
{
    /* CIA finishes the antenna delay and first path timestamp adjustment. */
    int rc = wait_status(DWT_INT_CIADONE_BIT_MASK, DWT_INT_CIAERR_BIT_MASK, 10);
    if (rc == OK) {
        uint8_t bytes[TIMESTAMP_BYTES];
        dwt_readrxtimestamp(bytes);
        *timestamp = read_le40(bytes);
    }
    return rc;
}

static void header(enum message type)
{
    sys_put_le32(FRAME_MAGIC, tx);
    tx[4] = (uint8_t)type;
    sys_put_le32(sequence, tx + 5);
    tx[9] = peer;
}

static int send_frame(uint16_t bytes, bool delayed)
{
    dwt_writesysstatuslo(DWT_INT_TXFRS_BIT_MASK);
    if (dwt_writetxdata(bytes, tx, 0) != DWT_SUCCESS) {
        return RADIO_ERROR;
    }
    dwt_writetxfctrl(bytes + FCS_LEN, 0, 0);
    if (dwt_starttx(delayed ? DWT_START_TX_DELAYED : DWT_START_TX_IMMEDIATE) != DWT_SUCCESS) {
        return RADIO_ERROR;
    }
    return wait_status(DWT_INT_TXFRS_BIT_MASK, 0, 30);
}

static int receive_frame(enum message type, uint16_t bytes, uint64_t *timestamp)
{
    dwt_writesysstatuslo(RX_CLEAR);
    dwt_setrxtimeout(RX_TIMEOUT_UUS);
    if (dwt_rxenable(DWT_START_RX_IMMEDIATE) != DWT_SUCCESS) {
        return RADIO_ERROR;
    }
    int rc = wait_status(DWT_INT_RXFCG_BIT_MASK, RX_ERRORS, 80);
    if (rc != OK) {
        return rc;
    }
    /* Check the exact length including the two-byte radio FCS before copying. */
    if (dwt_getframelength() != bytes + FCS_LEN) {
        return BAD_FRAME;
    }
    dwt_readrxdata(rx, bytes, 0);
    if (sys_get_le32(rx) != FRAME_MAGIC || rx[4] != type || rx[9] != peer) {
        return BAD_FRAME;
    }
    uint32_t received_sequence = sys_get_le32(rx + 5);
    if (type == POLL) {
        sequence = received_sequence;
    } else if (received_sequence != sequence) {
        return BAD_FRAME;
    }
    return rx_timestamp(timestamp);
}

static uint64_t schedule_reply(uint64_t received_at)
{
    /* DX_TIME uses the upper 32 bits and ignores their least significant
     * bit. Account for that alignment and the configured TX antenna delay. */
    uint32_t delayed = (uint32_t)(((received_at + REPLY_DELAY_DTU) & TS_MASK) >> 8);
    dwt_setdelayedtrxtime(delayed);
    return (((uint64_t)(delayed & ~UINT32_C(1)) << 8) + DSTWR_ANT_DELAY) & TS_MASK;
}

#if DSTWR_INITIATOR
static void initiator_loop(void)
{
    for (;;) {
        /* Only the addressed responder transmits during this exchange. */
        peer = 1u + sequence % DSTWR_RESPONDERS;
        sequence++;
        header(POLL);
        const char *stage = "poll_tx";
        int rc = send_frame(HEADER_BYTES, false);
        if (rc == OK) {
            uint64_t poll_tx = tx_timestamp(), response_rx;
            stage = "response_rx";
            rc = receive_frame(RESPONSE, HEADER_BYTES, &response_rx);
            if (rc == OK) {
                dwt_writesysstatuslo(RX_CLEAR);
                uint64_t final_tx = schedule_reply(response_rx);
                header(FINAL);
                write_le40(tx + HEADER_BYTES, poll_tx);
                write_le40(tx + HEADER_BYTES + TIMESTAMP_BYTES, response_rx);
                write_le40(tx + HEADER_BYTES + 2u * TIMESTAMP_BYTES, final_tx);
                stage = "final_tx";
                rc = send_frame(FINAL_BYTES, true);
                if (rc == OK && tx_timestamp() != final_tx) {
                    printk("DSTWR_TX_TIMESTAMP_MISMATCH seq=%u\n", sequence);
                }
            }
        }
        dwt_forcetrxoff();
        if (rc == OK) {
            printk("DSTWR_SENT seq=%u peer=%u\n", sequence, (unsigned)peer);
        } else {
            printk("DSTWR_ERROR seq=%u stage=%s rc=%d status=%08x\n",
                   sequence, stage, rc, last_status);
        }
        k_msleep(400);
    }
}
#else
static uint64_t elapsed(uint64_t end, uint64_t start)
{
    return (end - start) & TS_MASK;
}

static int report_distance(uint64_t poll_rx, uint64_t response_tx, uint64_t final_rx)
{
    const uint64_t poll_tx = read_le40(rx + HEADER_BYTES);
    const uint64_t response_rx = read_le40(rx + HEADER_BYTES + TIMESTAMP_BYTES);
    const uint64_t final_tx = read_le40(rx + HEADER_BYTES + 2u * TIMESTAMP_BYTES);
    /* Each subtraction stays within one radio's clock. The mask handles
     * rollover of its 40-bit timer during an exchange. */
    uint64_t ra = elapsed(response_rx, poll_tx);
    uint64_t rb = elapsed(final_rx, response_tx);
    uint64_t da = elapsed(final_tx, response_rx);
    uint64_t db = elapsed(response_tx, poll_rx);
    if (!ra || !rb || !da || !db || ra > MAX_INTERVAL_DTU || rb > MAX_INTERVAL_DTU ||
        da > MAX_INTERVAL_DTU || db > MAX_INTERVAL_DTU) {
        return BAD_INTERVAL;
    }

    double tof_ticks = ((double)ra * rb - (double)da * db) / ((double)ra + rb + da + db);
    double mm = tof_ticks * (1000.0 * AIR_SPEED_M_S / TICKS_PER_SECOND);
    if (!isfinite(mm) || fabs(mm) > 1000000.0) {
        return BAD_INTERVAL;
    }
    /* Keep the sign so an uncalibrated negative estimate remains visible. */
    int32_t distance_mm = (int32_t)lround(mm);
    printk("DSTWR_RANGE,%u,%d,%u,%u,%u,%u\n", sequence, distance_mm,
           (uint32_t)ra, (uint32_t)rb, (uint32_t)da, (uint32_t)db);
    return OK;
}

static void responder_loop(void)
{
    for (;;) {
        uint64_t poll_rx, final_rx;
        const char *stage = "poll_rx";
        int rc = receive_frame(POLL, HEADER_BYTES, &poll_rx);
        if (rc != OK) {
            dwt_forcetrxoff();
            continue;
        }
        dwt_writesysstatuslo(RX_CLEAR);
        (void)schedule_reply(poll_rx);
        header(RESPONSE);
        stage = "response_tx";
        rc = send_frame(HEADER_BYTES, true);
        if (rc == OK) {
            uint64_t response_tx = tx_timestamp();
            stage = "final_rx";
            rc = receive_frame(FINAL, FINAL_BYTES, &final_rx);
            if (rc == OK) {
                stage = "distance";
                rc = report_distance(poll_rx, response_tx, final_rx);
            }
        }
        dwt_forcetrxoff();
        if (rc != OK) {
            printk("DSTWR_ERROR seq=%u stage=%s rc=%d status=%08x\n",
                   sequence, stage, rc, last_status);
        }
    }
}
#endif

int main(void)
{
    const char *role = DSTWR_INITIATOR ? "initiator" : "responder";
    dw_device_init();
    dw3000_hw_wakeup_pin_low();
    Sleep(5);
    port_set_dw_ic_spi_slowrate();
    if (dwt_probe((struct dwt_probe_s *)&dw3000_probe_interf) != DWT_SUCCESS) {
        printk("DSTWR_FATAL probe role=%s\n", role);
        return -ENODEV;
    }
    port_set_dw_ic_spi_fastrate();
    if (dwt_initialise(DWT_DW_INIT) != DWT_SUCCESS || dwt_configure(&config) != DWT_SUCCESS) {
        printk("DSTWR_FATAL configuration role=%s\n", role);
        return -EIO;
    }
    dwt_setrxantennadelay(DSTWR_ANT_DELAY);
    dwt_settxantennadelay(DSTWR_ANT_DELAY);
    dwt_txconfig_t power = {.PGdly = 0x34, .power = 0xfefefefeu, .PGcount = 0};
    dwt_configuretxrf(&power);
    printk("DSTWR_READY role=%s channel=9 rate_kbps=6810 antenna_delay=%u id=%u targets=%u\n",
           role, DSTWR_ANT_DELAY, DSTWR_RESPONDER_ID, DSTWR_RESPONDERS);
#if DSTWR_INITIATOR
    initiator_loop();
#else
    responder_loop();
#endif
    return 0;
}
