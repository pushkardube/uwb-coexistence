/* DS-TWR timing and timestamp arithmetic follow the checked ranging sample. */
#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>

#include "deca_device_api.h"
#include "../../twr_checked_combined_common/checked.h"
#include "ranging.h"

#define RANGE_MAGIC UINT32_C(0x34724743)
#define RANGE_REPLY_DTU UINT64_C(159744000) /* 2,500 µs */
#define RANGE_CLEAR (SYS_STATUS_ALL_RX_GOOD | SYS_STATUS_ALL_RX_ERR | SYS_STATUS_ALL_RX_TO)
#define RANGE_RESPONSE_BYTES RANGE_POLL_BYTES
#define RANGE_FINAL_BYTES (RANGE_POLL_BYTES + 15u)
#define RANGE_RESULT_BYTES (RANGE_POLL_BYTES + 4u)
static uint8_t frame[RANGE_FINAL_BYTES];
static uint8_t received[RANGE_FINAL_BYTES];
static uint64_t t[6];
static uint32_t last_status;

enum frame_type { RANGE_POLL = 1, RANGE_RESPONSE, RANGE_FINAL, RANGE_RESULT };

static struct {
    uint16_t round;
    uint16_t attempt;
    uint8_t peer;
} address;

static void make_header(enum frame_type type)
{
    sys_put_le32(RANGE_MAGIC, frame);
    frame[4] = (uint8_t)type;
    sys_put_le16(address.round, frame + 5);
    sys_put_le16(address.attempt, frame + 7);
    frame[9] = address.peer;
}

static bool wait_status(uint32_t success, uint32_t failure, int timeout_ms)
{
    const int64_t deadline = k_uptime_get() + timeout_ms;
    do {
        uint32_t status = dwt_readsysstatuslo();
        last_status = status;
        if (status & failure) {
            return false;
        }
        if (status & success) {
            return true;
        }
        k_busy_wait(20);
    } while (k_uptime_get() < deadline);
    return false;
}

static bool send(uint8_t *frame, uint16_t length, bool delayed)
{
    dwt_writesysstatuslo(DWT_INT_TXFRS_BIT_MASK);
    if (dwt_writetxdata(length, frame, 0) != DWT_SUCCESS) {
        return false;
    }
    dwt_writetxfctrl(length + FCS_LEN, 0, 0);
    return dwt_starttx(delayed ? DWT_START_TX_DELAYED : DWT_START_TX_IMMEDIATE) == DWT_SUCCESS &&
           wait_status(DWT_INT_TXFRS_BIT_MASK, 0, 30);
}

static bool receive(uint16_t length, enum frame_type type)
{
    dwt_writesysstatuslo(RANGE_CLEAR);
    dwt_setrxtimeout(50000);
    if (dwt_rxenable(DWT_START_RX_IMMEDIATE) != DWT_SUCCESS ||
        !wait_status(DWT_INT_RXFCG_BIT_MASK, SYS_STATUS_ALL_RX_ERR | SYS_STATUS_ALL_RX_TO, 80)) {
        return false;
    }
    uint16_t wire_length = dwt_getframelength();
    if (wire_length != length + FCS_LEN) {
        printk("Range length rejected type=%u got=%u expected=%u\n", type, wire_length, length + FCS_LEN);
        return false;
    }
    dwt_readrxdata(received, length, 0);
    bool valid = sys_get_le32(received) == RANGE_MAGIC && received[4] == type &&
                 sys_get_le16(received + 5) == address.round &&
                 sys_get_le16(received + 7) == address.attempt && received[9] == address.peer;
    if (!valid) {
        printk("Range header rejected magic=%08x type=%u/%u round=%u/%u attempt=%u/%u peer=%u/%u\n",
               sys_get_le32(received), received[4], type, sys_get_le16(received + 5), address.round,
               sys_get_le16(received + 7), address.attempt, received[9], address.peer);
    }
    return valid;
}

static uint64_t tx_timestamp(void)
{
    uint8_t raw[5];
    dwt_readtxtimestamp(raw);
    return get_le(raw, sizeof(raw));
}

static bool rx_timestamp(uint64_t *timestamp)
{
    uint8_t raw[5];
    if (!wait_status(DWT_INT_CIADONE_BIT_MASK, DWT_INT_CIAERR_BIT_MASK, 10)) {
        return false;
    }
    dwt_readrxtimestamp(raw);
    *timestamp = get_le(raw, sizeof(raw));
    return true;
}

static uint64_t schedule_reply(uint64_t rx)
{
    uint32_t delayed = (uint32_t)(((rx + RANGE_REPLY_DTU) & TS40_MASK) >> 8);
    dwt_setdelayedtrxtime(delayed);
    return (((uint64_t)(delayed & ~UINT32_C(1)) << 8) + CORRIDOR_ANT_DELAY) & TS40_MASK;
}

int32_t corridor_range(uint16_t round, uint8_t peer, uint16_t attempt)
{
    address.round = round;
    address.attempt = attempt;
    address.peer = peer;
    int32_t distance = -RANGE_POLL_TX_FAILED;

    dwt_forcetrxoff();
    make_header(RANGE_POLL);
    if (!send(frame, RANGE_POLL_BYTES, false)) {
        goto end;
    }
    t[0] = tx_timestamp();
    distance = -RANGE_RESPONSE_MISSING;
    if (!receive(RANGE_RESPONSE_BYTES, RANGE_RESPONSE) ||
        !rx_timestamp(&t[3])) {
        printk("Range response missing peer=%u attempt=%u status=%08x\n",
               address.peer, address.attempt, last_status);
        goto end;
    }
    dwt_writesysstatuslo(RANGE_CLEAR);
    t[4] = schedule_reply(t[3]);
    make_header(RANGE_FINAL);
    put_le(frame + RANGE_POLL_BYTES, t[0], 5);
    put_le(frame + RANGE_POLL_BYTES + 5, t[3], 5);
    put_le(frame + RANGE_POLL_BYTES + 10, t[4], 5);
    distance = -RANGE_FINAL_TX_FAILED;
    if (send(frame, RANGE_FINAL_BYTES, true)) {
        distance = -RANGE_RESULT_MISSING;
        if (receive(RANGE_RESULT_BYTES, RANGE_RESULT)) {
            uint32_t mm = sys_get_le32(received + RANGE_POLL_BYTES);
            distance = -RANGE_DISTANCE_INVALID;
            if (mm > 0 && mm <= 300000 && tx_timestamp() == t[4]) {
                distance = (int32_t)mm;
            }
        }
    }
end:
    dwt_forcetrxoff();
    return distance;
}

void corridor_range_handle_poll(uint16_t round, uint8_t own_id)
{
    dwt_readrxdata(received, RANGE_POLL_BYTES, 0);
    if (sys_get_le32(received) != RANGE_MAGIC || received[9] != own_id || received[4] != RANGE_POLL) {
        return;
    }
    if (sys_get_le16(received + 5) != round || !rx_timestamp(&t[1])) {
        printk("Range poll rejected wire_round=%u local_round=%u status=%08x\n",
               sys_get_le16(received + 5), round, last_status);
        return;
    }

    address.round = round;
    address.attempt = sys_get_le16(received + 7);
    address.peer = own_id;
    dwt_writesysstatuslo(RANGE_CLEAR);
    (void)schedule_reply(t[1]);
    make_header(RANGE_RESPONSE);
    if (!send(frame, RANGE_RESPONSE_BYTES, true)) {
        printk("Range response TX failed status=%08x\n", last_status);
        return;
    }
    t[2] = tx_timestamp();
    if (!receive(RANGE_FINAL_BYTES, RANGE_FINAL) || !rx_timestamp(&t[5])) {
        printk("Range final missing status=%08x\n", last_status);
        return;
    }
    t[0] = get_le(received + RANGE_POLL_BYTES, 5);
    t[3] = get_le(received + RANGE_POLL_BYTES + 5, 5);
    t[4] = get_le(received + RANGE_POLL_BYTES + 10, 5);
    /* Compute on the responder as in basic_dstwr. A fourth frame only
     * returns the result so the TX can associate it with the burst. */
    double meters;
    uint32_t mm = 0;
    if (checked_distance(t, &meters) && meters >= 0.0005 && meters <= 300.0) {
        mm = (uint32_t)lround(meters * 1000.0);
    }
    dwt_writesysstatuslo(RANGE_CLEAR);
    k_msleep(3);
    make_header(RANGE_RESULT);
    sys_put_le32(mm, frame + RANGE_POLL_BYTES);
    (void)send(frame, RANGE_RESULT_BYTES, false);
}
