/* GATT control and paginated transcript for a single trend transaction. */
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/printk.h>

#include "trend_ble.h"

#define TREND_UUID(id) BT_UUID_128_ENCODE(id, 0x9124, 0x4d6c, 0x995e, 0x5b443ccd07d8)
#define WRITE_UUID 0x8a265f21
#define STATUS_UUID 0x8a265f22
#define PAGE_SELECT_UUID 0x8a265f23
#define PAGE_UUID 0x8a265f24
#define PAGE_BYTES 192

enum trend_state {
    TREND_IDLE, TREND_QUEUED, TREND_RUNNING, TREND_ARMED, TREND_DONE,
};

K_MUTEX_DEFINE(lock);
static struct trend_command request;
static enum trend_state state;
static atomic_t close_requested;
static atomic_t go_requested;
static char transcript[8192];
static uint16_t length;
static uint16_t page_start;
static uint16_t page_length;
static bool overflow;

static ssize_t write_command(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                             const void *buffer, uint16_t len, uint16_t offset, uint8_t flags)
{
    if (offset || (len != 11 && len != 19) || flags & BT_GATT_WRITE_FLAG_PREPARE) {
        return BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
    }
    const uint8_t *wire = buffer;
    if ((wire[0] == 'W') != (len == 19)) {
        return BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
    }
    struct trend_command command = {
        .operation = wire[0], .token = sys_get_le32(wire + 1),
        .kbps = sys_get_le16(wire + 5), .power = sys_get_le32(wire + 7),
    };
    if (len == 19) {
        command.sync_token = sys_get_le32(wire + 11);
        command.offset_us = (int32_t)sys_get_le32(wire + 15);
    }
    bool accepted = false;
    k_mutex_lock(&lock, K_FOREVER);
    bool control = command.token == request.token && !command.kbps && !command.power;
    if (command.operation == 'C' && control && state != TREND_IDLE &&
        (CORRIDOR_ROLE != 0 || request.operation == 'S' || request.operation == 'W')) {
        atomic_set(&close_requested, 1);
        accepted = true;
    } else if (command.operation == 'G' && control && state == TREND_ARMED &&
               request.operation == 'S') {
        atomic_set(&go_requested, 1);
        accepted = true;
    } else if ((state == TREND_IDLE || state == TREND_DONE) && trend_command_valid(&command)) {
        request = command;
        length = page_length = 0;
        overflow = false;
        atomic_clear(&close_requested);
        atomic_clear(&go_requested);
        state = TREND_QUEUED;
        accepted = true;
    }
    k_mutex_unlock(&lock);
    return accepted ? len : BT_GATT_ERR(BT_ATT_ERR_VALUE_NOT_ALLOWED);
}

static ssize_t read_status(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                           void *buffer, uint16_t len, uint16_t offset)
{
    uint8_t status[8];
    k_mutex_lock(&lock, K_FOREVER);
    sys_put_le32(request.token, status);
    status[4] = state;
    sys_put_le16(length, status + 5);
    status[7] = overflow;
    k_mutex_unlock(&lock);
    return bt_gatt_attr_read(conn, attr, buffer, len, offset, status, sizeof(status));
}

static ssize_t select_page(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                            const void *buffer, uint16_t len, uint16_t offset, uint8_t flags)
{
    if (offset || len != 8 || flags & BT_GATT_WRITE_FLAG_PREPARE) {
        return BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
    }
    const uint8_t *wire = buffer;
    uint16_t start = sys_get_le16(wire + 4);
    uint16_t count = sys_get_le16(wire + 6);
    k_mutex_lock(&lock, K_FOREVER);
    bool accepted = state == TREND_DONE && request.token == sys_get_le32(wire) &&
                    count && count <= PAGE_BYTES && (unsigned)start + count <= length;
    if (accepted) {
        page_start = start;
        page_length = count;
    }
    k_mutex_unlock(&lock);
    return accepted ? len : BT_GATT_ERR(BT_ATT_ERR_VALUE_NOT_ALLOWED);
}

static ssize_t read_page(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                          void *buffer, uint16_t len, uint16_t offset)
{
    k_mutex_lock(&lock, K_FOREVER);
    ssize_t count = bt_gatt_attr_read(conn, attr, buffer, len, offset,
                                      transcript + page_start, page_length);
    k_mutex_unlock(&lock);
    return count;
}

BT_GATT_SERVICE_DEFINE(corridor_trends,
    BT_GATT_PRIMARY_SERVICE(BT_UUID_DECLARE_128(TREND_UUID(0x8a265f20))),
    BT_GATT_CHARACTERISTIC(BT_UUID_DECLARE_128(TREND_UUID(WRITE_UUID)),
                           BT_GATT_CHRC_WRITE, BT_GATT_PERM_WRITE, NULL, write_command, NULL),
    BT_GATT_CHARACTERISTIC(BT_UUID_DECLARE_128(TREND_UUID(STATUS_UUID)),
                           BT_GATT_CHRC_READ, BT_GATT_PERM_READ, read_status, NULL, NULL),
    BT_GATT_CHARACTERISTIC(BT_UUID_DECLARE_128(TREND_UUID(PAGE_SELECT_UUID)),
                           BT_GATT_CHRC_WRITE, BT_GATT_PERM_WRITE, NULL, select_page, NULL),
    BT_GATT_CHARACTERISTIC(BT_UUID_DECLARE_128(TREND_UUID(PAGE_UUID)),
                           BT_GATT_CHRC_READ, BT_GATT_PERM_READ, read_page, NULL, NULL)
);

bool trend_ble_take(struct trend_command *command)
{
    k_mutex_lock(&lock, K_FOREVER);
    bool started = state == TREND_QUEUED;
    if (started) {
        *command = request;
        state = TREND_RUNNING;
    }
    k_mutex_unlock(&lock);
    return started;
}

bool trend_ble_close_requested(void)
{
    return atomic_get(&close_requested) != 0;
}

bool trend_ble_go_requested(void)
{
    return atomic_get(&go_requested) != 0;
}

void trend_ble_armed(void)
{
    k_mutex_lock(&lock, K_FOREVER);
    state = TREND_ARMED;
    k_mutex_unlock(&lock);
}

void trend_ble_log(const char *format, va_list args)
{
    k_mutex_lock(&lock, K_FOREVER);
    size_t available = sizeof(transcript) - length;
    int written = vsnprintk(transcript + length, available, format, args);
    if (written >= 0 && (size_t)written < available) {
        length += (uint16_t)written;
    } else {
        overflow = true;
    }
    k_mutex_unlock(&lock);
}

void trend_ble_finish(void)
{
    k_mutex_lock(&lock, K_FOREVER);
    state = TREND_DONE;
    k_mutex_unlock(&lock);
}
