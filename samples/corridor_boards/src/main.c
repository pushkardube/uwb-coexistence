/* Fixed transmitter and receiver for one-way corridor reception. SW2 controls the run.
 * Only the UWB receiver's RXBR determines the observed rate of a packet. */
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/hci.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>
#include <zephyr/random/random.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/printk.h>

#include "deca_device_api.h"
#include "deca_probe_interface.h"
#include "dw3000_hw.h"
#include "dw3000_spi.h"
#include "port.h"
#include "ranging.h"

#define PACKETS_PER_RATE 100u
#define MAX_ROUNDS 100u
#define MAGIC UINT32_C(0x33525043)
#define PAYLOAD_BYTES 14u
#define WAIT_FOR_TX_MS (180 * MSEC_PER_SEC)
#define OFFLINE_WINDOW_MS 18000
#define OFFLINE_RX_DELAY_MS 3000
#define OFFLINE_TX_DELAY_MS 5000
#define RX_TIMEOUT_UUS 50000u
#define RANGE_SAMPLES 5u
#define RANGE_ATTEMPTS 7u
#define RANGE_POWER UINT32_C(0xfefefefe)
#define TREND_WINDOW_MS 12000
#define RX_EVENTS (DWT_INT_RXFCG_BIT_MASK | SYS_STATUS_ALL_RX_ERR | SYS_STATUS_ALL_RX_TO)
#define RX_CLEAR (RX_EVENTS | SYS_STATUS_ALL_RX_GOOD)
#define CORRIDOR_UUID(id) BT_UUID_128_ENCODE(id, 0x9124, 0x4d6c, 0x995e, 0x5b443ccd07d8)

#if CORRIDOR_ROLE == 0
#define DEVICE_NAME "Corridor TX"
#define ROLE_NAME "tx"
#elif CORRIDOR_ROLE == 1
#define DEVICE_NAME "Corridor RX1"
#define ROLE_NAME "rx"
#else
#define DEVICE_NAME "Corridor RX2"
#define ROLE_NAME "rx2"
#endif

enum rate_index { RATE_850, RATE_6810, RATE_COUNT };
enum ending { MANUAL_CLOSE, TX_COMPLETE, WINDOW_TIMEOUT, RADIO_FAULT, BLE_CLOSE, SCHEDULED_CLOSE, SKIPPED };
enum packet_kind { DATA, WINDOW_START, WINDOW_END };
enum round_state { ROUND_IDLE, ROUND_STARTING, ROUND_ACTIVE, ROUND_CLOSING, ROUND_FULL, ROUND_OFFLINE };

struct result {
    uint16_t count[RATE_COUNT];
    uint16_t wrong_rate;
    uint16_t foreign_round;
    uint16_t receive_errors;
    /* TX records the measured distance. RX records packet counts by round. */
    uint32_t distance_mm;
    uint8_t range_samples;
    uint8_t range_error;
    uint16_t packet_round;
    uint16_t expected_round;
    uint32_t window_token;
    uint8_t window_verified;
    enum ending end;
};

struct trend_command {
    uint32_t token;
    uint32_t power;
    unsigned kbps;
    char operation;
};

struct rx_activity {
    volatile unsigned arms;
    volatile unsigned polls;
    volatile unsigned events;
    volatile unsigned good_frames;
    volatile unsigned evaluated;
    volatile unsigned bad_length;
    volatile unsigned bad_header;
    volatile unsigned ignored_state;
    volatile unsigned duplicates;
};

static const struct gpio_dt_spec button = GPIO_DT_SPEC_GET(DT_ALIAS(sw0), gpios);
static const struct gpio_dt_spec ready_led = GPIO_DT_SPEC_GET(DT_ALIAS(led3), gpios);
static const struct gpio_dt_spec done_led = GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios);
static const struct gpio_dt_spec fault_led = GPIO_DT_SPEC_GET(DT_ALIAS(led1), gpios);
static struct result archive[MAX_ROUNDS];
static unsigned stored;
static unsigned selected;
static atomic_t active_state;
static atomic_t active_round;
static atomic_t ble_connected;
K_MUTEX_DEFINE(archive_lock);
static const struct device *const console = DEVICE_DT_GET(DT_CHOSEN(zephyr_console));

#if CORRIDOR_ROLE != 0
struct rssi_sample { uint32_t power; uint16_t accum; uint8_t dgc; };
static struct rssi_sample rssi[RATE_COUNT][PACKETS_PER_RATE];
/* The radio thread owns these driver-facing buffers. Keep them separate
 * from the active result and poll counters, as in checked ranging. */
static uint8_t burst_rx[PAYLOAD_BYTES];
static dwt_nlos_alldiag_t burst_diag;
static uint8_t seen[RATE_COUNT][DIV_ROUND_UP(PACKETS_PER_RATE, 8)];
static struct rx_activity trend_activity;

static bool serial_command(uint8_t command)
{
    uint8_t value;
    return uart_poll_in(console, &value) == 0 && value == command;
}
#endif

/* Legacy rounds use a single 'g'. Trend commands are newline-terminated and
 * start with '!'. Only the radio thread reads UART or touches the DW3000. */
static bool serial_start(struct trend_command *trend)
{
    static char command[32];
    static unsigned used;
    static int64_t last_byte_ms;
    if (used && k_uptime_get() - last_byte_ms > 250) {
        used = 0;
    }
    uint8_t byte;
    while (uart_poll_in(console, &byte) == 0) {
        last_byte_ms = k_uptime_get();
        if (byte == '!') {
            command[0] = '!';
            used = 1;
        } else if (!used) {
            if (byte == 'g') {
                return true;
            }
        } else if (byte == '\n') {
            command[used] = '\0';
            used = 0;
            unsigned token, power, kbps;
            char operation, trailing;
            if (sscanf(command, "!%c,%8x,%u,%8x%c", &operation, &token, &kbps, &power, &trailing) != 4 ||
                !(token & UINT16_MAX)) {
                continue;
            }
            unsigned octet = power & 0xffu;
            bool rate_ok = kbps == 850 || kbps == 6810;
            bool power_ok = (octet & 3u) == 2u && power == octet * UINT32_C(0x01010101);
            bool valid = CORRIDOR_ROLE == 0 ?
                ((operation == 'R' && kbps == 0 && power == 0) ||
                 (operation == 'T' && rate_ok && power_ok)) :
                (operation == 'A' && (kbps == 0 || rate_ok) && power == 0);
            if (valid) {
                *trend = (struct trend_command){token, power, kbps, operation};
                return true;
            }
        } else if (used < sizeof(command) - 1) {
            command[used++] = byte;
        } else {
            used = 0;
        }
    }
    return false;
}

static dwt_config_t phy = {
    .chan = 9, .txPreambLength = DWT_PLEN_128, .rxPAC = DWT_PAC8,
    .txCode = 9, .rxCode = 9, .sfdType = DWT_SFD_DW_8,
    .dataRate = DWT_BR_850K, .phrMode = DWT_PHRMODE_STD,
    .phrRate = DWT_PHRRATE_STD, .sfdTO = 129,
    .stsMode = DWT_STS_MODE_OFF, .stsLength = DWT_STS_LEN_64,
    .pdoaMode = DWT_PDOA_M0,
};

/* The phone can inspect any completed round after the run. Selecting 0
 * follows the latest round. BLE callbacks only access the stored results. */
static ssize_t select_record(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                             const void *buf, uint16_t len, uint16_t offset, uint8_t flags)
{
    const uint8_t *bytes = buf;
    unsigned round = 0;
    if (offset || len == 0 || len > 3) {
        return BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
    }
    for (unsigned i = 0; i < len; i++) {
        if (bytes[i] < '0' || bytes[i] > '9') {
            return BT_GATT_ERR(BT_ATT_ERR_VALUE_NOT_ALLOWED);
        }
        round = round * 10u + bytes[i] - '0';
    }
    k_mutex_lock(&archive_lock, K_FOREVER);
    if (round > stored) {
        k_mutex_unlock(&archive_lock);
        return BT_GATT_ERR(BT_ATT_ERR_VALUE_NOT_ALLOWED);
    }
    selected = round;
    k_mutex_unlock(&archive_lock);
    return len;
}

static ssize_t read_record(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                           void *buf, uint16_t len, uint16_t offset)
{
    static const char *const endings[] = {"manual", "sent", "timeout", "radio_fault", "ble", "scheduled", "skipped"};
    char line[128];
    int length;
    k_mutex_lock(&archive_lock, K_FOREVER);
    unsigned round = selected ? selected : stored;
    if (round) {
        const struct result *r = &archive[round - 1];
        length = snprintk(line, sizeof(line), "%s,%u,%u,%u,%u,%u,%u,%s,%u,%u,%u,%u,%u,%u,%u\n",
                         ROLE_NAME, round, (unsigned)r->count[RATE_850],
                         (unsigned)r->count[RATE_6810], (unsigned)r->wrong_rate,
                         (unsigned)r->foreign_round, (unsigned)r->receive_errors,
                         endings[r->end], r->distance_mm, (unsigned)r->range_samples,
                         (unsigned)r->packet_round, (unsigned)r->expected_round, (unsigned)r->range_error,
                         r->window_token, (unsigned)r->window_verified);
    } else {
        length = snprintk(line, sizeof(line), "%s,no completed rounds\n", ROLE_NAME);
    }
    k_mutex_unlock(&archive_lock);
    return bt_gatt_attr_read(conn, attr, buf, len, offset, line, (uint16_t)length);
}

static ssize_t read_control(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                            void *buf, uint16_t len, uint16_t offset)
{
    static const char *const states[] = {"idle", "starting", "active", "closing", "full", "starting"};
    const char *state = states[atomic_get(&active_state)];
    return bt_gatt_attr_read(conn, attr, buf, len, offset, state, strlen(state));
}

static ssize_t write_control(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                             const void *buf, uint16_t len, uint16_t offset, uint8_t flags)
{
    if (offset || (len != 5 && len != 2)) {
        return BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
    }
    /* The radio loop owns SPI. The BLE callback only signals it. */
#if CORRIDOR_ROLE == 0
    if (len == 5 && memcmp(buf, "skip", 4) == 0) {
        unsigned round = ((const uint8_t *)buf)[4];
        k_mutex_lock(&archive_lock, K_FOREVER);
        if (round != stored + 1 || stored >= MAX_ROUNDS ||
            !atomic_cas(&active_state, ROUND_IDLE, ROUND_CLOSING)) {
            k_mutex_unlock(&archive_lock);
            return BT_GATT_ERR(BT_ATT_ERR_VALUE_NOT_ALLOWED);
        }
        archive[stored++] = (struct result){.end = SKIPPED};
        atomic_set(&active_state, stored == MAX_ROUNDS ? ROUND_FULL : ROUND_IDLE);
        k_mutex_unlock(&archive_lock);
        return len;
    }
#endif
    if (len == 2 && memcmp(buf, "go", 2) == 0 &&
        atomic_cas(&active_state, ROUND_IDLE, ROUND_OFFLINE)) {
        return len;
    }
    if (len == 5 && memcmp(buf, "start", 5) == 0 &&
        atomic_cas(&active_state, ROUND_IDLE, ROUND_STARTING)) {
        return len;
    }
#if CORRIDOR_ROLE != 0
    if (len == 5 && memcmp(buf, "close", 5) == 0 &&
        atomic_cas(&active_state, ROUND_ACTIVE, ROUND_CLOSING)) {
        return len;
    }
#endif
    return BT_GATT_ERR(BT_ATT_ERR_VALUE_NOT_ALLOWED);
}

BT_GATT_SERVICE_DEFINE(corridor_archive,
    BT_GATT_PRIMARY_SERVICE(BT_UUID_DECLARE_128(CORRIDOR_UUID(0x8a265f10))),
    BT_GATT_CHARACTERISTIC(BT_UUID_DECLARE_128(CORRIDOR_UUID(0x8a265f11)),
                           BT_GATT_CHRC_READ, BT_GATT_PERM_READ, read_record, NULL, NULL),
    BT_GATT_CHARACTERISTIC(BT_UUID_DECLARE_128(CORRIDOR_UUID(0x8a265f12)),
                           BT_GATT_CHRC_WRITE, BT_GATT_PERM_WRITE, NULL, select_record, NULL),
    BT_GATT_CHARACTERISTIC(BT_UUID_DECLARE_128(CORRIDOR_UUID(0x8a265f13)),
                           BT_GATT_CHRC_READ | BT_GATT_CHRC_WRITE,
                           BT_GATT_PERM_READ | BT_GATT_PERM_WRITE, read_control, write_control, NULL)
);

static const struct bt_data advertising[] = {
    BT_DATA_BYTES(BT_DATA_FLAGS, BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR),
    BT_DATA(BT_DATA_NAME_COMPLETE, DEVICE_NAME, sizeof(DEVICE_NAME) - 1),
};

static void start_advertising(struct k_work *work);
K_WORK_DELAYABLE_DEFINE(advertising_work, start_advertising);

static void start_advertising(struct k_work *work)
{
    ARG_UNUSED(work);
    if (atomic_get(&ble_connected)) {
        return;
    }
    int rc = bt_le_adv_start(BT_LE_ADV_CONN_FAST_2, advertising, ARRAY_SIZE(advertising), NULL, 0);
    if (rc && rc != -EALREADY) {
        k_work_reschedule(&advertising_work, K_SECONDS(1));
    }
}

/* Zephyr stops connectable advertising on connection. Restart once the
 * connection slot is free so each archived round can be read later. */
static void connection_recycled(void)
{
    k_work_reschedule(&advertising_work, K_NO_WAIT);
}

static void connected(struct bt_conn *conn, uint8_t error)
{
    ARG_UNUSED(conn);
    if (!error) {
        atomic_set(&ble_connected, 1);
    }
}

static void disconnected(struct bt_conn *conn, uint8_t reason)
{
    ARG_UNUSED(conn);
    ARG_UNUSED(reason);
    atomic_clear(&ble_connected);
}

BT_CONN_CB_DEFINE(corridor_connection_callbacks) = {
    .connected = connected,
    .disconnected = disconnected,
    .recycled = connection_recycled,
};

/* Debounce both edges so a held SW2 starts only one round. */
static bool button_press(void)
{
    static bool last_raw, stable;
    static int64_t changed;
    bool raw = gpio_pin_get_dt(&button) > 0;
    int64_t now = k_uptime_get();
    if (raw != last_raw) {
        last_raw = raw;
        changed = now;
    }
    if (raw != stable && now - changed >= 25) {
        stable = raw;
        return stable;
    }
    return false;
}

static void disconnect_client(struct bt_conn *conn, void *context)
{
    ARG_UNUSED(context);
    /* The laptop may already have disconnected. A pending disconnect or a
     * slot that is no longer connected needs no further action here. */
    (void)bt_conn_disconnect(conn, BT_HCI_ERR_REMOTE_USER_TERM_CONN);
}

static void disconnect_before_radio(void)
{
    /* Allow the GATT write response to go out, then close any remaining link
     * from the peripheral while the radio thread can still sleep. */
    const int64_t start = k_uptime_get();
    k_msleep(300);
    bt_conn_foreach(BT_CONN_TYPE_LE, disconnect_client, NULL);
    k_sleep(K_TIMEOUT_ABS_MS(start + (CORRIDOR_ROLE == 0 ? OFFLINE_TX_DELAY_MS : OFFLINE_RX_DELAY_MS)));
}

/* The two-byte DW3000 SPI header carries the register file and subaddress. */
static bool read_register(uint8_t file, uint8_t subaddress, uint32_t *word)
{
    uint8_t header[] = {0x40u | (file << 1) | (subaddress >> 6), (uint8_t)(subaddress << 2)};
    uint8_t bytes[4];
    if (dw3000_spi_read(sizeof(header), header, sizeof(bytes), bytes)) {
        return false;
    }
    *word = sys_get_le32(bytes);
    return true;
}

static unsigned rate_kbps(enum rate_index rate)
{
    return rate == RATE_850 ? 850u : 6810u;
}

static void apply_tx_power(uint32_t word)
{
    dwt_txconfig_t power = {.PGdly = 0x34, .power = word, .PGcount = 0};
    dwt_configuretxrf(&power);
}

static bool configure_radio(enum rate_index rate)
{
    phy.dataRate = rate == RATE_850 ? DWT_BR_850K : DWT_BR_6M8;
    if (dwt_configure(&phy) != DWT_SUCCESS) {
        return false;
    }
    dwt_setrxantennadelay(CORRIDOR_ANT_DELAY);
    dwt_settxantennadelay(CORRIDOR_ANT_DELAY);
    return true;
}

static bool initialize_radio(void)
{
    dw_device_init();
    dw3000_hw_wakeup_pin_low();
    Sleep(5);
    port_set_dw_ic_spi_slowrate();
    if (dwt_probe((struct dwt_probe_s *)&dw3000_probe_interf) != DWT_SUCCESS) {
        return false;
    }
    port_set_dw_ic_spi_fastrate();
    return dwt_initialise(DWT_DW_INIT) == DWT_SUCCESS && configure_radio(RATE_6810);
}

#if CORRIDOR_ROLE == 0
static void measure_distance(uint16_t round, uint8_t peer, struct result *result)
{
    uint32_t samples[RANGE_SAMPLES];
    unsigned valid = 0;
    for (uint16_t attempt = 1; attempt <= RANGE_ATTEMPTS && valid < RANGE_SAMPLES; attempt++) {
        int32_t mm = corridor_range(round, peer, attempt);
        if (mm > 0) {
            /* Keep the few valid samples sorted for the median. */
            unsigned index = valid++;
            while (index > 0 && samples[index - 1] > (uint32_t)mm) {
                samples[index] = samples[index - 1];
                index--;
            }
            samples[index] = (uint32_t)mm;
        } else {
            result->range_error = (uint8_t)-mm;
        }
        k_msleep(25);
    }
    result->range_samples = (uint8_t)valid;
    if (valid >= 3) {
        result->distance_mm = (samples[(valid - 1) / 2] + samples[valid / 2]) / 2;
    }
}

static bool send_packet(uint8_t *packet, enum rate_index rate)
{
    dwt_writesysstatuslo(DWT_INT_TXFRS_BIT_MASK);
    if (dwt_writetxdata(PAYLOAD_BYTES, packet, 0) != DWT_SUCCESS) {
        return false;
    }
    dwt_writetxfctrl(PAYLOAD_BYTES + FCS_LEN, 0, 0);
    uint32_t tx_info;
    if (!read_register(0, 0x24, &tx_info) || ((tx_info >> 10) & 1u) != (unsigned)rate ||
        dwt_starttx(DWT_START_TX_IMMEDIATE) != DWT_SUCCESS) {
        return false;
    }
    int64_t deadline = k_uptime_get() + 30;
    do {
        if (dwt_readsysstatuslo() & DWT_INT_TXFRS_BIT_MASK) {
            return true;
        }
        k_busy_wait(20);
    } while (k_uptime_get() < deadline);
    return false;
}

static bool send_burst(uint8_t *packet, enum rate_index rate, struct result *result)
{
    packet[8] = (uint8_t)rate;
    packet[9] = DATA;
    for (uint16_t seq = 0; seq < PACKETS_PER_RATE; seq++) {
        sys_put_le16(seq, packet + 6);
        if (!send_packet(packet, rate)) {
            return false;
        }
        result->count[rate]++;
        k_msleep(15);
    }
    return true;
}

static void report_ranges(const struct trend_command *trend)
{
    if (!configure_radio(RATE_6810)) {
        return;
    }
    apply_tx_power(RANGE_POWER);
    for (uint8_t peer = 1; peer <= CORRIDOR_RECEIVERS; peer++) {
        struct result range = {0};
        measure_distance((uint16_t)trend->token, peer, &range);
        printk("TREND_RANGE,%u,%u,%u,%u,%u\n", trend->token, peer,
               range.distance_mm, range.range_samples, range.range_error);
    }
}

static void run_trend_tx(const struct trend_command *trend)
{
    if (trend->operation == 'R') {
        report_ranges(trend);
        return;
    }
    struct result result = {0};
    enum rate_index rate = trend->kbps == 850 ? RATE_850 : RATE_6810;
    uint32_t observed_power = 0;
    bool success = false;
    if (configure_radio(rate)) {
        apply_tx_power(trend->power);
        /* TX_POWER is in file 1, offset 0x0c. Read it before transmitting. */
        if (read_register(1, 0x0c, &observed_power) && observed_power == trend->power) {
            uint8_t packet[PAYLOAD_BYTES] = {0};
            sys_put_le32(MAGIC, packet);
            sys_put_le16((uint16_t)trend->token, packet + 4);
            sys_put_le32(trend->token, packet + 10);
            success = send_burst(packet, rate, &result);
        }
    }
    printk("TREND_TX,%u,%u,%u,%u,%u\n", trend->token, rate_kbps(rate),
           observed_power, result.count[rate], success ? TX_COMPLETE : RADIO_FAULT);
}

static enum ending run_round(uint16_t round, struct result *result)
{
    if (!configure_radio(RATE_6810)) {
        return RADIO_FAULT;
    }
    apply_tx_power(RANGE_POWER);
    for (uint8_t peer = 1; peer <= CORRIDOR_RECEIVERS; peer++) {
        struct result range = {0};
        measure_distance(round, peer, &range);
        printk("CORRIDOR_RANGE,%u,%u,%u,%u,%u\n", round, peer,
               range.distance_mm, range.range_samples, range.range_error);
        if (peer == 1) {
            result->distance_mm = range.distance_mm;
            result->range_samples = range.range_samples;
            result->range_error = range.range_error;
        }
    }
    k_msleep(100);

    uint8_t packet[PAYLOAD_BYTES] = {0};
    sys_put_le32(MAGIC, packet);
    sys_put_le16(round, packet + 4);
    result->window_token = sys_rand32_get() | 1u;
    sys_put_le32(result->window_token, packet + 10);
    result->packet_round = sys_get_le16(packet + 4);
    for (enum rate_index rate = RATE_850; rate < RATE_COUNT; rate++) {
        dwt_forcetrxoff();
        if (!configure_radio(rate)) {
            return RADIO_FAULT;
        }
        apply_tx_power(RANGE_POWER);
        packet[8] = (uint8_t)rate;
        if (rate == RATE_850) {
            packet[9] = WINDOW_START;
            if (!send_packet(packet, rate)) return RADIO_FAULT;
            k_msleep(15);
        }
        if (!send_burst(packet, rate, result)) {
            return RADIO_FAULT;
        }
        k_msleep(300);
    }
    packet[9] = WINDOW_END;
    if (!send_packet(packet, RATE_6810)) return RADIO_FAULT;
    result->window_verified = 1;
    return TX_COMPLETE;
}
#else
static void increment(uint16_t *value)
{
    if (*value < UINT16_MAX) {
        (*value)++;
    }
}

static bool count_frame(struct result *result, const struct trend_command *trend,
                        struct rx_activity *activity)
{
    uint8_t *packet = burst_rx;
    if (activity) {
        activity->evaluated++;
    }
    if (dwt_getframelength() != PAYLOAD_BYTES + FCS_LEN) {
        if (activity) {
            activity->bad_length++;
        }
        return true;
    }
    dwt_readrxdata(packet, sizeof(burst_rx), 0);
    uint16_t seq = sys_get_le16(packet + 6);
    uint8_t announced_rate = packet[8];
    if (sys_get_le32(packet) != MAGIC || seq >= PACKETS_PER_RATE || announced_rate >= RATE_COUNT ||
        packet[9] > WINDOW_END) {
        if (activity) {
            activity->bad_header++;
        }
        return true;
    }
    result->packet_round = sys_get_le16(packet + 4);
    result->expected_round = (uint16_t)atomic_get(&active_round);
    if (result->packet_round != result->expected_round) {
        increment(&result->foreign_round);
        return true;
    }

    uint32_t token = sys_get_le32(packet + 10);
    if (trend && (packet[9] != DATA || token != trend->token)) {
        increment(&result->foreign_round);
        return true;
    }
    uint32_t info;
    if (!read_register(0, 0x4c, &info)) {
        return false;
    }
    unsigned observed_rate = (info >> 13) & 1u;
    if (observed_rate != announced_rate || (trend && rate_kbps(observed_rate) != trend->kbps)) {
        increment(&result->wrong_rate);
        return true;
    }
    if (packet[9] == WINDOW_START && observed_rate == RATE_850 && token &&
        !result->window_token && !result->count[RATE_850] && !result->count[RATE_6810]) {
        result->window_token = token;
    }
    if (packet[9] == WINDOW_END && observed_rate == RATE_6810 && token && token == result->window_token) {
        result->window_verified = 1;
    }
    if (packet[9] != DATA || result->window_verified) {
        if (activity) {
            activity->ignored_state++;
        }
        return true;
    }
    if (result->window_token && token != result->window_token) {
        increment(&result->foreign_round);
        return true;
    }
    uint8_t mask = BIT(seq % 8);
    uint8_t *byte = &seen[observed_rate][seq / 8];
    if (!(*byte & mask)) {
        *byte |= mask;
        result->count[observed_rate]++;
        /* Save diagnostics while they still describe this packet. Calculate
         * RSSI and print after the window to keep the receiver responsive. */
        burst_diag = (dwt_nlos_alldiag_t){.diag_type = IPATOV};
        int64_t limit = k_uptime_get() + 2;
        uint32_t flags;
        do {
            flags = dwt_readsysstatuslo();
        } while (!(flags & (DWT_INT_CIADONE_BIT_MASK | DWT_INT_CIAERR_BIT_MASK)) && k_uptime_get() < limit);
        if ((flags & DWT_INT_CIADONE_BIT_MASK) && !(flags & DWT_INT_CIAERR_BIT_MASK) &&
            dwt_nlos_alldiag(&burst_diag) == DWT_SUCCESS) {
            rssi[observed_rate][seq] = (struct rssi_sample){
                burst_diag.cir_power, burst_diag.accumCount, burst_diag.D};
        }
    } else if (activity) {
        activity->duplicates++;
    }
    return true;
}

static enum ending run_receiver(struct result *result, bool offline,
                                const struct trend_command *trend, struct rx_activity *activity)
{
    if (!configure_radio(trend && trend->kbps == 850 ? RATE_850 : RATE_6810)) {
        return RADIO_FAULT;
    }
    memset(rssi, 0, sizeof(rssi));
    dwt_configciadiag(DW_CIA_DIAG_LOG_ALL);
    apply_tx_power(RANGE_POWER);
    memset(seen, 0, sizeof(seen));
    const int64_t window_end = k_uptime_get() +
        (trend ? TREND_WINDOW_MS : (offline ? OFFLINE_WINDOW_MS : WAIT_FOR_TX_MS));
    for (;;) {
        /* Follow checked ranging: clear, arm a bounded RX, poll for a
         * good frame or error, then rearm after processing the event. */
        dwt_writesysstatuslo(RX_CLEAR);
        dwt_setrxtimeout(RX_TIMEOUT_UUS);
        if (dwt_rxenable(DWT_START_RX_IMMEDIATE) != DWT_SUCCESS) {
            return RADIO_FAULT;
        }
        if (trend) {
            activity->arms++;
        }
        if (atomic_cas(&active_state, ROUND_STARTING, ROUND_ACTIVE) ||
            atomic_cas(&active_state, ROUND_OFFLINE, ROUND_ACTIVE)) {
            if (trend) {
                printk("TREND_ARMED,%u,%u,%u\n", CORRIDOR_ROLE, trend->token, trend->kbps);
            } else {
                printk("CORRIDOR_ARMED,%u,%u\n", CORRIDOR_ROLE, (unsigned)atomic_get(&active_round));
            }
        }
        gpio_pin_set_dt(&ready_led, 1);
        int64_t poll_end = k_uptime_get() + 80;
        do {
            if (atomic_get(&active_state) == ROUND_CLOSING) {
                return BLE_CLOSE;
            }
            if (k_uptime_get() >= window_end) {
                return offline ? SCHEDULED_CLOSE : WINDOW_TIMEOUT;
            }
            if ((!trend && button_press()) || serial_command('c')) {
                return MANUAL_CLOSE;
            }
            uint32_t status;
            if (trend) {
                if (!read_register(0, 0x44, &status) || status == UINT32_MAX) {
                    return RADIO_FAULT;
                }
                activity->polls++;
            } else {
                status = dwt_readsysstatuslo();
            }
            if (status & RX_EVENTS) {
                if (trend) {
                    activity->events++;
                    if (status & DWT_INT_RXFCG_BIT_MASK) {
                        activity->good_frames++;
                    }
                }
                if (status & SYS_STATUS_ALL_RX_ERR) {
                    increment(&result->receive_errors);
                } else if (status & DWT_INT_RXFCG_BIT_MASK) {
                    if ((!trend || !trend->kbps) && dwt_getframelength() == RANGE_POLL_BYTES + FCS_LEN) {
                        corridor_range_handle_poll((uint16_t)atomic_get(&active_round), CORRIDOR_ROLE);
                    } else if ((!trend || trend->kbps) && !count_frame(result, trend, activity)) {
                        return RADIO_FAULT;
                    }
                }
                break;
            }
            k_busy_wait(20);
        } while (k_uptime_get() < poll_end);
        dwt_forcetrxoff();
    }
}

static void report_rssi(uint32_t id, bool trend)
{
    for (unsigned rate = 0; rate < RATE_COUNT; rate++) {
        for (unsigned seq = 0; seq < PACKETS_PER_RATE; seq++) {
            const struct rssi_sample *sample = &rssi[rate][seq];
            if (!sample->power || !sample->accum || sample->dgc > 7) {
                continue;
            }
            double db = 10.0 * log10((sample->power * 2097152.0) /
                        ((double)sample->accum * sample->accum)) - 121.7 + 6.0 * sample->dgc;
            printk("%s,%u,%u,%u,%u,%d,%u,%u,%u\n", trend ? "TREND_RSSI" : "CORRIDOR_RSSI",
                   CORRIDOR_ROLE, id, rate_kbps(rate), seq, (int)lround(db * 1000.0),
                   sample->power, sample->accum, sample->dgc);
        }
    }
}

static void run_trend_rx(const struct trend_command *trend)
{
    struct result result = {.window_token = trend->token};
    struct rx_activity *activity = &trend_activity;
    *activity = (struct rx_activity){0};
    result.end = run_receiver(&result, false, trend, activity);
    dwt_forcetrxoff();
    printk("TREND_RX,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u\n",
           CORRIDOR_ROLE, trend->token, trend->kbps, result.count[RATE_850] + result.count[RATE_6810],
           result.wrong_rate, result.foreign_round, result.receive_errors,
           activity->arms, activity->polls, activity->events, result.end);
    if (trend->kbps && activity->arms) {
        printk("TREND_RX_DIAG,%u,%u,%u,%u,%u,%u,%u,%u\n",
               CORRIDOR_ROLE, trend->token, activity->good_frames,
               activity->evaluated, activity->bad_length, activity->bad_header,
               activity->ignored_state, activity->duplicates);
        report_rssi(trend->token, true);
    }
}
#endif

int main(void)
{
    if (gpio_pin_configure_dt(&button, GPIO_INPUT) ||
        gpio_pin_configure_dt(&ready_led, GPIO_OUTPUT_INACTIVE) ||
        gpio_pin_configure_dt(&done_led, GPIO_OUTPUT_INACTIVE) ||
        gpio_pin_configure_dt(&fault_led, GPIO_OUTPUT_INACTIVE)) {
        return -ENODEV;
    }
    if (!initialize_radio() || bt_enable(NULL)) {
        gpio_pin_set_dt(&fault_led, 1);
        return -EIO;
    }
    k_work_reschedule(&advertising_work, K_NO_WAIT);
    while (atomic_get(&active_state) != ROUND_FULL) {
        atomic_val_t start;
        struct trend_command trend = {0};
        while ((start = atomic_get(&active_state)) != ROUND_STARTING && start != ROUND_OFFLINE) {
            if (start == ROUND_FULL) {
                return 0;
            }
            if (button_press() || serial_start(&trend)) {
                if (atomic_cas(&active_state, ROUND_IDLE, ROUND_STARTING)) {
                    start = ROUND_STARTING;
                    break;
                }
                trend = (struct trend_command){0};
            }
            k_usleep(250);
        }
        gpio_pin_set_dt(&done_led, 0);
        gpio_pin_set_dt(&fault_led, 0);
        if (trend.token) {
            atomic_set(&active_round, (uint16_t)trend.token);
#if CORRIDOR_ROLE == 0
            atomic_set(&active_state, ROUND_ACTIVE);
            run_trend_tx(&trend);
#else
            run_trend_rx(&trend);
#endif
            dwt_forcetrxoff();
            gpio_pin_set_dt(&ready_led, 0);
            atomic_set(&active_state, ROUND_IDLE);
            printk("TREND_END,%u,%u\n", CORRIDOR_ROLE, trend.token);
            continue;
        }
        /* Derive the wire ID and archive index from a single round counter.
         * Keep the active ID stable for receive checks and ranging replies. */
        atomic_set(&active_round, stored + 1u);
        if (start == ROUND_OFFLINE) {
            disconnect_before_radio();
        }
#if CORRIDOR_ROLE == 0
        atomic_set(&active_state, ROUND_ACTIVE);
        gpio_pin_set_dt(&ready_led, 1);
#endif
        struct result result = {0};
#if CORRIDOR_ROLE == 0
        result.end = run_round((uint16_t)atomic_get(&active_round), &result);
#else
        result.end = run_receiver(&result, start == ROUND_OFFLINE, NULL, NULL);
#endif
        dwt_forcetrxoff();
        k_mutex_lock(&archive_lock, K_FOREVER);
        archive[stored++] = result;
        k_mutex_unlock(&archive_lock);
        printk("CORRIDOR_DONE,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u\n", CORRIDOR_ROLE, stored,
               result.count[RATE_850], result.count[RATE_6810], result.wrong_rate,
               result.foreign_round, result.receive_errors, (unsigned)result.end,
               result.window_token, (unsigned)result.window_verified);
#if CORRIDOR_ROLE != 0
        report_rssi(stored, false);
#endif
        printk("CORRIDOR_LOG_END,%u,%u\n", CORRIDOR_ROLE, stored);
        gpio_pin_set_dt(&ready_led, 0);
        bool verify = result.end == MANUAL_CLOSE || result.end == TX_COMPLETE ||
                      result.end == BLE_CLOSE || result.end == SCHEDULED_CLOSE;
        gpio_pin_set_dt(&done_led, verify);
        gpio_pin_set_dt(&fault_led, !verify || result.wrong_rate || result.foreign_round || stored == MAX_ROUNDS);

        /* TX does not poll SW2 during a burst. Require release before
         * accepting the next press on either role. */
        while (gpio_pin_get_dt(&button) > 0) {
            (void)button_press();
            k_msleep(5);
        }
        atomic_set(&active_state, stored == MAX_ROUNDS ? ROUND_FULL : ROUND_IDLE);
        /* Also request advertising after a run in case the link closed
         * while UWB was active. A connected host keeps its current link. */
        k_work_reschedule(&advertising_work, K_NO_WAIT);
    }
    return 0;
}
