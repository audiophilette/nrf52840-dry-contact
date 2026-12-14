
/*
 * nRF52840 Wireless Dry Contact Sensor
 * Version 0.0.1
 *
 * Initial BTHome v2 advertising test.
 * Battery and contact values are simulated.
 */

#include <zephyr/kernel.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>

#include <stdint.h>
#include <stdbool.h>

/* Test configuration */

#define UPDATE_INTERVAL_SECONDS 10
#define BATTERY_PERCENT 95
#define BATTERY_MILLIVOLTS 4100

static uint8_t packet_id = 0;
static bool contact_state = false;

/*
 * BTHome v2 service data.
 *
 * UUID:         0xFCD2
 * Device info:  0x40 (v2, unencrypted, periodic)
 * Packet ID:    0x00
 * Battery:      0x01
 * Voltage:      0x0C
 * Boolean:      0x0F
 */

static uint8_t bthome_data[] = {
    0xD2, 0xFC,
    0x40,

    0x00, 0x00,
    0x01, BATTERY_PERCENT,

    0x0C,
    BATTERY_MILLIVOLTS & 0xFF,
    (BATTERY_MILLIVOLTS >> 8) & 0xFF,

    0x0F, 0x00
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
        1600,
        1600,
        NULL
    );

static void update_payload(void)
{
    bthome_data[4] = packet_id;
    bthome_data[11] = contact_state ? 1 : 0;
}

int main(void)
{
    int err;

    printk("\n");
    printk("nRF52840 Dry Contact Sensor\n");
    printk("BTHome v2 test firmware\n");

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

    while (true) {
        printk(
            "Packet: %u | Contact: %s | Battery: %u%%\n",
            packet_id,
            contact_state ? "ON" : "OFF",
            BATTERY_PERCENT
        );

        k_sleep(K_SECONDS(UPDATE_INTERVAL_SECONDS));

        contact_state = !contact_state;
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
        }
    }

    return 0;
}

