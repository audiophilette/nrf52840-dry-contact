
/*
 * nRF52840 Wireless Dry Contact Sensor
 * Version 0.0.4
 *
 * Event-driven BTHome v2 advertising.
 * GPIO interrupt wakeup with software debounce.
 * Periodic heartbeat.
 * Battery readings remain simulated.
 */

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>
#include <zephyr/drivers/adc.h>

#include <errno.h>
#include <stdint.h>
#include <stdbool.h>

/* ==================================================
 * Configuration
 * ================================================== */

#define CONTACT_PIN           17
#define DEBOUNCE_MS           50

#define ADV_INTERVAL          160
#define ADV_DURATION_SECONDS  10
#define HEARTBEAT_SECONDS     3600

#define BATTERY_OFFSET_MV     100

static uint16_t battery_mv = 0;
static uint8_t battery_percent = 0;

static const struct adc_dt_spec battery_adc =
    ADC_DT_SPEC_GET(DT_PATH(zephyr_user));


/* ==================================================
 * Application state
 * ================================================== */

static const struct device *gpio0 =
    DEVICE_DT_GET(DT_NODELABEL(gpio0));

static struct gpio_callback contact_callback;

static struct k_work_delayable debounce_work;
static struct k_work_delayable advertising_stop_work;
static struct k_work_delayable heartbeat_work;

static uint8_t packet_id = 0;
static bool contact_state = false;
static bool advertising_active = false;

/* ==================================================
 * BTHome v2 payload
 * ================================================== */

static uint8_t bthome_data[] = {
    0xD2, 0xFC,
    0x44,

    0x00, 0x00,       /* Packet ID */
    0x01, 0x00,       /* Battery percentage */
    0x0C, 0x00, 0x00, /* Battery voltage */
    0x0F, 0x00        /* Generic boolean */
};

static const struct bt_data advertising_data[] = {
    BT_DATA_BYTES(
        BT_DATA_FLAGS,
        BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR
    ),

    BT_DATA(
        BT_DATA_SVC_DATA16,
        bthome_data,
        sizeof(bthome_data)
    ),

    BT_DATA(
        BT_DATA_NAME_COMPLETE,
        CONFIG_BT_DEVICE_NAME,
        sizeof(CONFIG_BT_DEVICE_NAME) - 1
    )
};

static const struct bt_le_adv_param *adv_params =
    BT_LE_ADV_PARAM(
        BT_LE_ADV_OPT_USE_IDENTITY,
        ADV_INTERVAL,
        ADV_INTERVAL,
        NULL
    );

/* ==================================================
 * Bluetooth payload management
 * ================================================== */


/* ==================================================
 * Battery monitoring
 * ================================================== */

/*
 * Approximate single-cell LiPo discharge curve.
 * Voltage-based estimation, not a true fuel gauge.
 */

static uint8_t voltage_to_percent(uint16_t mv)
{
    static const struct {
        uint16_t mv;
        uint8_t percent;
    } curve[] = {
        {4200, 100},
        {4100,  90},
        {4000,  80},
        {3900,  65},
        {3800,  45},
        {3700,  25},
        {3600,  10},
        {3500,   5},
        {3300,   0}
    };

    if (mv >= curve[0].mv) {
        return 100;
    }

    for (size_t i = 1; i < ARRAY_SIZE(curve); i++) {
        if (mv >= curve[i].mv) {

            uint32_t voltage_range =
                curve[i - 1].mv - curve[i].mv;

            uint32_t percent_range =
                curve[i - 1].percent -
                curve[i].percent;

            return curve[i].percent +
                ((uint32_t)(mv - curve[i].mv) *
                 percent_range) / voltage_range;
        }
    }

    return 0;
}

static int battery_init(void)
{
    if (!adc_is_ready_dt(&battery_adc)) {
        printk("Battery ADC unavailable\n");
        return -ENODEV;
    }

    return adc_channel_setup_dt(&battery_adc);
}

static int battery_update(void)
{
    int err;
    int16_t sample;
    int32_t mv;

    struct adc_sequence sequence = {
        .buffer = &sample,
        .buffer_size = sizeof(sample),
    };

    err = adc_sequence_init_dt(
        &battery_adc,
        &sequence
    );

    if (err) {
        return err;
    }

    err = adc_read_dt(
        &battery_adc,
        &sequence
    );

    if (err) {
        printk("Battery ADC read failed: %d\n", err);
        return err;
    }

    mv = sample;

    err = adc_raw_to_millivolts_dt(
        &battery_adc,
        &mv
    );

    if (err) {
        return err;
    }

    /* Compensate for internal VDDH divider. */

    mv = (mv * 5) + BATTERY_OFFSET_MV;

    if (mv < 0 || mv > 5500) {
        printk("Invalid supply voltage: %d mV\n",
               (int)mv);
        return -ERANGE;
    }

    battery_mv = (uint16_t)mv;
    battery_percent = voltage_to_percent(battery_mv);

    printk(
        "Battery: %u mV (%u%% estimated)\n",
        battery_mv,
        battery_percent
    );

    return 0;
}

static void update_payload(void)
{
    bthome_data[4] = packet_id;

    bthome_data[6] = battery_percent;

    bthome_data[8] = battery_mv & 0xFF;
    bthome_data[9] = (battery_mv >> 8) & 0xFF;

    bthome_data[11] = contact_state ? 1 : 0;
}


/* ==================================================
 * Stop advertising and return to idle
 * ================================================== */

static void advertising_stop_handler(struct k_work *work)
{
    int err;

    ARG_UNUSED(work);

    if (!advertising_active) {
        return;
    }

    err = bt_le_adv_stop();

    if (err) {
        printk("Advertising stop failed: %d\n", err);

        /* Retry instead of advertising indefinitely. */

        k_work_reschedule(
            &advertising_stop_work,
            K_SECONDS(1)
        );

        return;
    }

    advertising_active = false;

    printk("Advertising stopped; entering idle\n");
}

/* ==================================================
 * Start or refresh advertising burst
 * ================================================== */

static void publish_state(const char *reason)
{
    int err;
    err = battery_update();

    if (err) {
        printk("Battery measurement failed: %d\n", err);
    }
    packet_id++;
    update_payload();

    if (advertising_active) {

        err = bt_le_adv_update_data(
            advertising_data,
            ARRAY_SIZE(advertising_data),
            NULL,
            0
        );

    } else {

        err = bt_le_adv_start(
            adv_params,
            advertising_data,
            ARRAY_SIZE(advertising_data),
            NULL,
            0
        );
    }

    if (err) {
        printk("Advertising operation failed: %d\n", err);
        return;
    }

    advertising_active = true;

    printk(
        "%s | Packet: %u | Contact: %s\n",
        reason,
        packet_id,
        contact_state ? "CLOSED" : "OPEN"
    );

    /*
     * Restart the advertising countdown.
     * Every event gets a full transmission window.
     */

    k_work_reschedule(
        &advertising_stop_work,
        K_SECONDS(ADV_DURATION_SECONDS)
    );
}

/* ==================================================
 * Periodic heartbeat
 * ================================================== */

static void heartbeat_handler(struct k_work *work)
{
    int value;

    ARG_UNUSED(work);

    /*
     * Re-read the physical input as an additional
     * safeguard against missed GPIO transitions.
     */

    value = gpio_pin_get(gpio0, CONTACT_PIN);

    if (value >= 0) {
        contact_state = (value == 0);
    }

    publish_state("HEARTBEAT");

    k_work_reschedule(
        &heartbeat_work,
        K_SECONDS(HEARTBEAT_SECONDS)
    );
}

/* ==================================================
 * Debounced contact handling
 * ================================================== */

static void debounce_handler(struct k_work *work)
{
    int value;
    bool new_state;

    ARG_UNUSED(work);

    value = gpio_pin_get(gpio0, CONTACT_PIN);

    if (value < 0) {
        printk("GPIO read failed: %d\n", value);
        return;
    }

    new_state = (value == 0);

    if (new_state == contact_state) {
        return;
    }

    contact_state = new_state;

    publish_state("CONTACT CHANGE");
}

/* ==================================================
 * GPIO interrupt handler
 * ================================================== */

static void contact_isr(
    const struct device *dev,
    struct gpio_callback *cb,
    uint32_t pins
)
{
    ARG_UNUSED(dev);
    ARG_UNUSED(cb);
    ARG_UNUSED(pins);

    k_work_reschedule(
        &debounce_work,
        K_MSEC(DEBOUNCE_MS)
    );
}

/* ==================================================
 * Main application
 * ================================================== */

int main(void)
{
    int err;
    int value;

    printk("\n");
    printk("nRF52840 Dry Contact Sensor v0.0.3\n");

    if (!device_is_ready(gpio0)) {
        printk("GPIO controller unavailable\n");
        return -1;
    }

    /*
     * External 100K pull-up.
     * No internal pull-up or pull-down.
     */

    err = gpio_pin_configure(
        gpio0,
        CONTACT_PIN,
        GPIO_INPUT
    );

    if (err) {
        printk("GPIO configuration failed: %d\n", err);
        return err;
    }

    k_work_init_delayable(
        &debounce_work,
        debounce_handler
    );

    k_work_init_delayable(
        &advertising_stop_work,
        advertising_stop_handler
    );

    k_work_init_delayable(
        &heartbeat_work,
        heartbeat_handler
    );

    k_sleep(K_MSEC(DEBOUNCE_MS));

    value = gpio_pin_get(gpio0, CONTACT_PIN);

    if (value < 0) {
        printk("Initial GPIO read failed: %d\n", value);
        return value;
    }

    contact_state = (value == 0);

    /* Initialize Bluetooth once. */

    err = battery_init();

    if (err) {
        printk("Battery ADC initialization failed: %d\n",
               err);
        return err;
    }

    err = bt_enable(NULL);

    if (err) {
        printk("Bluetooth initialization failed: %d\n", err);
        return err;
    }

    printk("Bluetooth initialized\n");

    /* Publish initial state. */

    publish_state("BOOT");

    /* Register GPIO interrupt callback. */

    gpio_init_callback(
        &contact_callback,
        contact_isr,
        BIT(CONTACT_PIN)
    );

    err = gpio_add_callback(
        gpio0,
        &contact_callback
    );

    if (err) {
        printk("GPIO callback failed: %d\n", err);
        return err;
    }

    err = gpio_pin_interrupt_configure(
        gpio0,
        CONTACT_PIN,
        GPIO_INT_EDGE_BOTH
    );

    if (err) {
        printk("GPIO interrupt setup failed: %d\n", err);
        return err;
    }

    /* Recheck input after Bluetooth initialization. */

    k_work_reschedule(
        &debounce_work,
        K_MSEC(DEBOUNCE_MS)
    );

    /* Schedule first periodic heartbeat. */

    k_work_reschedule(
        &heartbeat_work,
        K_SECONDS(HEARTBEAT_SECONDS)
    );

    printk("Dry contact sensor ready\n");

    /*
     * Main thread remains suspended.
     *
     * Zephyr's idle thread handles CPU sleep.
     * GPIO interrupts and scheduled work wake
     * the processor when needed.
     */

    while (true) {
        k_sleep(K_FOREVER);
    }

    return 0;
}

