#ifndef CORRIDOR_TREND_BLE_H
#define CORRIDOR_TREND_BLE_H

#include <stdbool.h>
#include <stdarg.h>
#include <stdint.h>

struct trend_command {
    uint32_t token;
    uint32_t power;
    unsigned kbps;
    char operation;
    uint32_t sync_token;
    int32_t offset_us;
};

#define TREND_MAX_OFFSET_US 3000

bool trend_command_valid(const struct trend_command *command);
bool trend_ble_take(struct trend_command *command);
bool trend_ble_close_requested(void);
bool trend_ble_go_requested(void);
void trend_ble_armed(void);
void trend_ble_log(const char *format, va_list args);
void trend_ble_finish(void);

#endif
