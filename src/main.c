
/*
 * nRF52840 Wireless Dry Contact Sensor
 * Version 0.0.2
 *
 * Physical dry-contact input with debounce.
 * Battery readings remain simulated.
 */

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>

#include <stdint.h>
#include <stdbool.h>

/* ==================================================
 * Configuration
 * ================================================== */

#define CONTACT_PIN          17
#define DEBOUNCE_MS          50

#define BATTERY_PERCENT      95
#define BATTERY_MILLIVOLTS   4100

/* Bluetooth advertising interval in 0.625ms units */
#define ADV_INTERVAL         1600

/* ==================================================
 * Application state
 * ================================================== */

static const struct device *gpio0 =
    DEVICE_DT_GET(DT_NODELABEL(gpio0));

static struct gpio_callback contact_callback;
static struct k_work_delayable debounce_work;

static uint8_t packet_id = 0;
static bool contact_state = false;

/* ==================================================
 * BTHome v2 payload
 * ================================================== */

static uint8_t bthome_data[] = {
    0xD2, 0xFC,       /* BTHome UUID */
    0x40,             /* Version 2, unencrypted */

    0x00, 0x00,       /* Packet ID */
    0x01, BATTERY_PERCENT,

    0x0C,             /* Battery voltage */
    BATTERY_MILLIVOLTS & 0xFF,
    (BATTERY_MILLIVOLTS >> 8) & 0xFF,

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

static void update_payload(void)
{
    bthome_data[4] = packet_id;
    bthome_data[11] = contact_state ? 1 : 0;
}

static void publish_contact_state(void)
{
    int err;

    packet_id++;
    update_payload();

    err = bt_le_adv_update_data(
        advertising_data,
        ARRAY_SIZE(advertising_data),
        NULL,
        0
    );

    if (err) {
        printk("Advertisement update failed: %d\n", err);
        return;
    }

    printk(
        "Packet: %u | Contact: %s\n",
        packet_id,
        contact_state ? "CLOSED" : "OPEN"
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

    /*
     * Active-low input:
     * Open switch   = high voltage = OFF
     * Closed switch = ground       = ON
     */

    new_state = (value == 0);

    if (new_state == contact_state) {
        return;
    }

    contact_state = new_state;
    publish_contact_state();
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

    /*
     * Restart the debounce timer on every edge.
     * Bluetooth operations occur in the work handler,
     * not in interrupt context.
     */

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
    printk("nRF52840 Dry Contact Sensor v0.0.2\n");

    /* Verify GPIO controller */

    if (!device_is_ready(gpio0)) {
        printk("GPIO controller unavailable\n");
        return -1;
    }

    /*
     * Configure P0.17 as an input.
     * No internal pull-up or pull-down.
     * External 100K resistor provides pull-up.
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

    /* Allow input to settle */

    k_sleep(K_MSEC(DEBOUNCE_MS));

    value = gpio_pin_get(gpio0, CONTACT_PIN);

    if (value < 0) {
        printk("Initial GPIO read failed: %d\n", value);
        return value;
    }

    contact_state = (value == 0);

    printk(
        "Initial contact state: %s\n",
        contact_state ? "CLOSED" : "OPEN"
    );

    /* Initialize Bluetooth */

    err = bt_enable(NULL);

    if (err) {
        printk("Bluetooth initialization failed: %d\n", err);
        return err;
    }

    printk("Bluetooth initialized\n");

    update_payload();

    err = bt_le_adv_start(
        adv_params,
        advertising_data,
        ARRAY_SIZE(advertising_data),
        NULL,
        0
    );

    if (err) {
        printk("Advertising failed: %d\n", err);
        return err;
    }

    printk("BTHome advertising started\n");

    /* Register GPIO interrupt callback */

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

    /* Detect both opening and closing */

    err = gpio_pin_interrupt_configure(
        gpio0,
        CONTACT_PIN,
        GPIO_INT_EDGE_BOTH
    );

    if (err) {
        printk("GPIO interrupt setup failed: %d\n", err);
        return err;
    }

    /*
     * Recheck the input in case it changed
     * during Bluetooth initialization.
     */

    k_work_reschedule(
        &debounce_work,
        K_MSEC(DEBOUNCE_MS)
    );

    printk("Dry contact sensor ready\n");

    /*
     * No polling loop required.
     * GPIO interrupts handle contact changes.
     */

    while (true) {
        k_sleep(K_FOREVER);
    }

    return 0;
}

