/* Compare the time of equal-length UWB frames on one DWM3001CDK. */
#include <errno.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/kernel.h>

#include "deca_device_api.h"
#include "deca_probe_interface.h"
#include "dw3000_hw.h"
#include "port.h"

#define PAYLOAD_BYTES 100
#define FRAMES_PER_RATE 8
#define TX_TIMEOUT_MS 20

/* The scope sees the same start-to-completion interval as the USB report,
 * with the GPIO writes adding a small amount of marker overhead. */
static const struct gpio_dt_spec timing =
    GPIO_DT_SPEC_GET(DT_PATH(zephyr_user), timing_gpios);

static dwt_config_t phy = {
    .chan = 9,
    .txPreambLength = DWT_PLEN_256,
    .rxPAC = DWT_PAC16,
    .txCode = 9,
    .rxCode = 9,
    .sfdType = DWT_SFD_DW_8,
    .dataRate = DWT_BR_850K,
    .phrMode = DWT_PHRMODE_STD,
    .phrRate = DWT_PHRRATE_STD,
    .sfdTO = 1 + 256 + 8 - 16,
    .stsMode = DWT_STS_MODE_OFF,
    .stsLength = DWT_STS_LEN_64,
    .pdoaMode = DWT_PDOA_M0,
};

struct test_rate {
    dwt_uwb_bit_rate_e mode;
    unsigned kbps;
};

static const struct test_rate rates[] = {
    { DWT_BR_850K, 850 },
    { DWT_BR_6M8, 6810 },
};

static uint8_t payload[PAYLOAD_BYTES];

static int time_frame(uint32_t *duration_us)
{
    /* Load the identical frame before starting the clock. Clear TXFRS so the
     * previous frame cannot end this measurement early. */
    dwt_writesysstatuslo(DWT_INT_TXFRS_BIT_MASK);
    if (dwt_writetxdata(sizeof(payload), payload, 0) != DWT_SUCCESS) {
        return -EIO;
    }
    dwt_writetxfctrl(sizeof(payload) + FCS_LEN, 0, 0);

    /* Timestamp arithmetic uses unsigned differences so a counter wrap is safe. */
    const uint32_t timeout_cycles = k_ms_to_cyc_ceil32(TX_TIMEOUT_MS);
    gpio_pin_set_dt(&timing, 1);
    uint32_t start = k_cycle_get_32();
    if (dwt_starttx(DWT_START_TX_IMMEDIATE) != DWT_SUCCESS) {
        gpio_pin_set_dt(&timing, 0);
        return -EIO;
    }

    do {
        if (dwt_readsysstatuslo() & DWT_INT_TXFRS_BIT_MASK) {
            uint32_t elapsed = k_cycle_get_32() - start;
            gpio_pin_set_dt(&timing, 0);
            *duration_us = k_cyc_to_us_near32(elapsed);
            return 0;
        }
        k_busy_wait(5);
    } while (k_cycle_get_32() - start < timeout_cycles);

    gpio_pin_set_dt(&timing, 0);
    dwt_forcetrxoff();
    return -ETIMEDOUT;
}

static int run_rate(const struct test_rate *rate)
{
    dwt_forcetrxoff();
    /* Change the payload rate and keep the rest of the PHY and TX power fixed. */
    phy.dataRate = rate->mode;
    if (dwt_configure(&phy) != DWT_SUCCESS) {
        return -EIO;
    }
    dwt_txconfig_t power = { .PGdly = 0x34, .power = 0x0E0E0E0E, .PGcount = 0 };
    dwt_configuretxrf(&power);

    uint32_t total = 0;
    uint32_t shortest = UINT32_MAX;
    uint32_t longest = 0;
    for (unsigned i = 0; i < FRAMES_PER_RATE; i++) {
        uint32_t duration_us;
        int rc = time_frame(&duration_us);
        if (rc != 0) {
            return rc;
        }
        total += duration_us;
        shortest = MIN(shortest, duration_us);
        longest = MAX(longest, duration_us);
        /* Space marker pulses for the scope without including the gap in timing. */
        k_msleep(40);
    }
    printk("%u kbps | %u/%u TX done | START_TX to TXFRS (us): mean %u, min %u, max %u\n",
           rate->kbps, FRAMES_PER_RATE, FRAMES_PER_RATE, total / FRAMES_PER_RATE,
           shortest, longest);
    return 0;
}

int main(void)
{
    if (!gpio_is_ready_dt(&timing) || gpio_pin_configure_dt(&timing, GPIO_OUTPUT_INACTIVE) != 0) {
        printk("Timing GPIO unavailable\n");
        return -ENODEV;
    }
    dw_device_init();
    dw3000_hw_wakeup_pin_low();
    Sleep(5);
    port_set_dw_ic_spi_slowrate();
    if (dwt_probe((struct dwt_probe_s *)&dw3000_probe_interf) != DWT_SUCCESS) {
        printk("DW3000 not detected\n");
        return -ENODEV;
    }
    port_set_dw_ic_spi_fastrate();
    if (dwt_initialise(DWT_DW_INIT) != DWT_SUCCESS) {
        printk("DW3000 initialization failed\n");
        return -EIO;
    }

    /* Repeat the same data pattern and frame length in both tests. */
    for (size_t i = 0; i < sizeof(payload); i++) {
        payload[i] = (uint8_t)i;
    }
    printk("UWB rate test | channel 9 | %u data bytes + %u FCS bytes\n",
           (unsigned)sizeof(payload), (unsigned)FCS_LEN);
    printk("Timing pin: J10 pin 15 (P0.28)\n");
    while (true) {
        for (size_t i = 0; i < ARRAY_SIZE(rates); i++) {
            int rc = run_rate(&rates[i]);
            if (rc != 0) {
                printk("%u kbps | rate test failed: %d\n", rates[i].kbps, rc);
                return rc;
            }
            k_msleep(700);
        }
    }
}
