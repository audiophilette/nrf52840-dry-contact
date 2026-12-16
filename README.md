# nrf52840-dry-contact [This is kind of garbage, don't use it]

A small, battery-powered Bluetooth Low Energy (BLE) dry-contact sensor for Home Assistant, built around an inexpensive nRF52840 Pro Micro / SuperMini development board and native Zephyr firmware.

The sensor broadcasts unencrypted BTHome v2 advertisements directly to Home Assistant. No Wi-Fi, MQTT broker, pairing, ESPHome installation, or external BTHome firmware component is required.

Originally developed to monitor water tank float switches, the design is intended for general-purpose **voltage-free contact monitoring**, including condensate overflow switches, reed switches and other passive mechanical contacts.

## Project status

The v0.0.4 prototype has demonstrated native BTHome discovery, physical switch detection, battery-only operation and supply-voltage measurement on the tested SuperMini board. Event-driven advertising is implemented; long-duration heartbeat reliability and actual idle/advertising current still need systematic validation.

## Features

- nRF52840 ARM Cortex-M4F, 64 MHz, 1 MB flash, 256 KB RAM.
- Native Zephyr Bluetooth broadcaster with BTHome v2 service data.
- Active-low dry-contact input on P0.17, with an external 100 kΩ pull-up.
- Interrupt-driven detection of both contact edges and 50 ms software debounce.
- Advertising bursts at approximately 100 ms intervals for 10 seconds after a state change, startup or heartbeat.
- New contact events restart the advertising window.
- Independent hourly heartbeat; contact changes do not postpone it.
- Bluetooth advertising stopped between bursts; Zephyr idle sleep with retained application state, rather than a full reboot on each event.
- Battery voltage estimated using the internal SAADC VDDHDIV5 channel; no external fuel-gauge IC required on the tested board.
- Approximate battery percentage derived from a configurable voltage curve.
- USB-C UF2 firmware updates using the factory bootloader.

## Hardware

| Item | Notes |
| --- | --- |
| nRF52840 Pro Micro / SuperMini board | Nice!Nano-compatible clone; tested board marked V1940 |
| 100 kΩ resistor | External GPIO pull-up |
| Passive dry-contact switch | Float switch, reed switch or similar |
| Single-cell rechargeable LiPo battery | 3.7 V nominal, 4.2 V full charge; prototype batteries in the 2500–3000 mAh range |
| Battery pigtail | Match the battery connector and verify polarity |
| Separate switch pigtail | Use a physically incompatible connector to prevent accidental battery connection |
| Enclosure | Optional; allow clearance for soldered components and battery |

The tested boards were purchased as a four-pack for US$17.99 (approximately $4.50 each). This is a historical purchase price, not a current supplier quote. Clone revisions may differ in regulator, charger, diode, pinout and sleep current.

### Wiring

Disconnect USB and battery before soldering.

```text
          VCC (regulated supply)
                    |
                  100 kΩ
                    |
 P0.17 / 017 -------+------- Dry contact ------- GND

 Battery positive ------------------------------ B+
 Battery negative ------------------------------ B-
```

| Board marking | Connection |
| --- | --- |
| VCC | One end of 100 kΩ resistor |
| 017 (P0.17) | Other resistor end and one switch lead |
| GND | Other switch lead |
| B+ | Positive battery terminal |
| B- | Negative battery terminal |

The firmware configures P0.17 as an input without internal pull-up or pull-down. An open switch reads high (OFF); a closed switch reads low (ON). A disconnected switch is indistinguishable from an open switch with this wiring.

Verify VCC and battery polarity with a multimeter. At 3.3 V, the pull-up draws approximately 33 µA with the contact closed. Never connect the battery directly to the GPIO or use RAW/B+ as the pull-up supply. The input is for isolated, voltage-free contacts only; never connect HVAC 24 VAC or other powered circuits directly.

Use a compatible protected single-cell LiPo and verify the board's charging circuit and temperature limits. Charging current and charger IC on the tested clone have not been confirmed. Do not use primary cells or NiMH batteries with the onboard lithium charger. Avoid placing ordinary LiPo batteries in hot attics. For HVAC applications, retain the independent overflow safety cutoff; this project is a supplemental monitor, not a safety interlock.

## Firmware architecture

```text
Boot --> initialize GPIO, ADC and BLE --> advertise current state
                                              |
                                    stop advertising after 10 s
                                              |
                                         System ON idle
                                              |
                        +---------------------+------------------+
                        |                                        |
                    GPIO edge                             Hourly heartbeat
                        |                                        |
                 debounce 50 ms                          re-read contact
                        |                                        |
                        +-------- measure voltage ---------------+
                                              |
                                     update BTHome payload
                                              |
                                     start/refresh advertising
```

GPIO interrupts schedule delayed work; Bluetooth API calls occur outside the ISR. Debounce, heartbeat and advertising-stop work handlers manage normal runtime activity. This is not System OFF or a guarantee of a particular sleep current. Logging, USB/UART, clock configuration and board-level leakage may affect idle consumption.

### Configuration

Current firmware settings are in `src/main.c` (milliseconds or seconds as indicated):

| Symbol | Prototype value | Purpose |
| --- | --- | --- |
| `CONTACT_PIN` | 17 | GPIO port 0, pin 17 |
| `DEBOUNCE_MS` | 50 | Contact debounce |
| `ADV_INTERVAL` | 160 | BLE interval in 0.625 ms units = 100 ms |
| `ADV_DURATION_SECONDS` | 10 | Advertising burst duration |
| `HEARTBEAT_SECONDS` | 3600 | Independent heartbeat interval |
| `BATTERY_OFFSET_MV` | 100 recommended for tested board | Provisional calibration; verify locally |

`prj.conf` enables Bluetooth broadcasting, GPIO and ADC. `app.overlay` defines the SAADC channel. The advertised name is configured with `CONFIG_BT_DEVICE_NAME` (prototype: `NRF Contact`). Keep the name short enough for the legacy 31-byte advertising payload.

### BTHome payload

| Field | Encoding |
| --- | --- |
| Service UUID | `0xFCD2` (little-endian bytes `D2 FC`) |
| Device information | `0x44` — v2, unencrypted, trigger-based |
| Packet ID | Object `0x00`, uint8, incremented for each publication |
| Battery | Object `0x01`, uint8 percent |
| Voltage | Object `0x0C`, uint16 little-endian millivolts |
| Generic boolean | Object `0x0F`, 0=open, 1=closed |

The same packet ID is repeated during a burst for deduplication. Packet IDs wrap after 255 and are not persisted across power cycles in the prototype. No BLE connection or acknowledgment is required; delivery is best-effort.

## Build environment

The prototype was built on an Apple Silicon Mac using Homebrew, Python 3.12.16 and Zephyr SDK 1.0.1. The exact Zephyr source revision has not yet been pinned in a project manifest. Other platforms may work but have not been tested here.

### Install Zephyr (macOS)

If you already have a working Zephyr workspace, skip this setup.

```sh
brew install cmake ninja gperf python@3.12 ccache dtc wget xz libmagic
mkdir -p ~/zephyrproject
cd ~/zephyrproject
/opt/homebrew/bin/python3.12 -m venv .venv
source .venv/bin/activate
python -m pip install --upgrade pip setuptools wheel
python -m pip install west
west init .
west update
west zephyr-export
west packages pip --install
cd ~/zephyrproject/zephyr
west sdk install -t arm-zephyr-eabi
```

Use Python 3.12 rather than the default Homebrew Python if it is newer. Python 3.15 caused a `ruamel.yaml.clib` build failure (`cannot import name 'Str' from 'ast'`) in the original setup. Recreating the virtual environment with Python 3.12 resolved it; no source repositories needed to be downloaded again.

`west update` may download a substantial number of repositories. The SDK setup reported that macOS host tools were unavailable; this did not prevent compilation or UF2 flashing.

### Build the application

Place this repository at `~/githome/nrf52840-dry-contact`, or adjust the path below. Run `west build` **from inside the Zephyr workspace** so its extension commands are available.

```sh
cd ~/zephyrproject
source .venv/bin/activate
APP="$HOME/githome/nrf52840-dry-contact"
west boards | grep promicro
west build -p always \
  -b promicro_nrf52840/nrf52840/uf2 \
  -d "$APP/build" "$APP"
```

For subsequent C source changes, an incremental build is usually sufficient:

```sh
cd ~/zephyrproject
west build -d ~/githome/nrf52840-dry-contact/build
```

Use a pristine build after changes to board selection, overlays or build configuration when necessary.

The firmware output is `build/zephyr/zephyr.uf2` inside the application repository. A CMake warning about an empty `drivers__bluetooth` library appeared in the successful prototype build; it did not prevent native Bluetooth operation.

For reproducibility, record the working Zephyr revision before updating the workspace:

```sh
git -C ~/zephyrproject/zephyr rev-parse HEAD
west manifest --freeze > /tmp/zephyr-manifest-frozen.yml
```

Review the frozen manifest before adopting it as a project manifest.

## Flashing the board

The tested factory bootloader identifies itself as:

```text
UF2 Bootloader 0.6.0
Model: nice!nano
Board-ID: nRF52840-nicenano
SoftDevice: S140 version 6.1.1
Date: Jun 19 2021
```

The UF2 build target starts application firmware at `0x26000`, verified on the tested board. Do not assume the same layout for unrelated boards or bootloaders.

1. Connect the board using a USB data cable.
2. Momentarily bridge RST to GND twice in quick succession. Do not short supply pins. Disconnecting the battery was helpful on the tested clone when entering the bootloader.
3. Confirm that `/Volumes/NICENANO` appears.
4. Before the first flash, save the factory application and bootloader identification outside version control:

   ```sh
   cp /Volumes/NICENANO/CURRENT.UF2 ~/githome/nrf52840-dry-contact/factory-backup.uf2
   cp /Volumes/NICENANO/INFO_UF2.TXT ~/githome/nrf52840-dry-contact/INFO_UF2.TXT
   ```

   `CURRENT.UF2` is a useful application backup, not necessarily a complete flash/bootloader backup.

5. Copy the new application:

   ```sh
   cp -X ~/githome/nrf52840-dry-contact/build/zephyr/zephyr.uf2 /Volumes/NICENANO/
   ```

6. The board should reboot automatically and the volume should disappear. Verify operation in Home Assistant.

On macOS, normal `cp` may complain about extended attributes when the bootloader disconnects after receiving the firmware. `cp -X` avoids copying those attributes. A disappeared volume alone does not establish successful application execution.

The tested clone showed a pulsing red LED in bootloader mode and a solid blue LED during apparent charging. LED colors and charging behavior vary between revisions. The sensor application does not intentionally light an LED.

## Home Assistant

Enable Bluetooth in Home Assistant, using a supported adapter or Bluetooth proxy within range. After flashing, open **Settings → Devices & services** and look for the discovered BTHome device (`NRF Contact` in the prototype). Add it to the BTHome integration.

Expected entities:

- **Generic binary sensor:** ON when the switch is closed; OFF when open.
- **Battery:** approximate percentage, calculated from voltage.
- **Voltage:** estimated battery voltage in volts.

The Bluetooth address should remain stable on a given board across normal operation. Verify after reflashing if Home Assistant discovers a second device.

The trigger-based BTHome flag is intended for infrequent/event-driven broadcasts. An hourly heartbeat publishes current contact and battery data even if the switch has not changed. A separate Home Assistant availability watchdog of approximately three hours is desirable, but has not been implemented or validated here. Do not assume a normal entity availability indicator proves the sensor is alive. A watchdog should track real received reports, not merely state changes; identical readings may be deduplicated or absent from history.

## Battery measurement and calibration

The internal Nordic SAADC measures VDDH through its VDDHDIV5 input. In the prototype overlay, the ADC uses a 12-bit resolution, internal reference, gain 1/2 and 40 µs acquisition time. Software converts the ADC sample to millivolts, multiplies by five, then applies `BATTERY_OFFSET_MV`.

VDDH is a supply rail, not a dedicated battery terminal measurement. USB power and the board's power path can affect its value. Only calibrate with USB disconnected and the board powered by the battery.

Initial measured result:

| Measurement | Result |
| --- | --- |
| Battery terminals (multimeter) | 3.92 V |
| Uncorrected VDDH reading (Home Assistant) | 3.82 V |
| Difference | +100 mV |
| Uncorrected estimated charge | 49% |

A provisional `BATTERY_OFFSET_MV` of 100 was recommended. Verify the actual source setting, then compare measurements at full and partial charge. The discrepancy may come from the power-path diode and ADC accuracy; it may vary with load, temperature and board revision. A fixed offset is not a precision calibration.

The firmware uses piecewise linear interpolation between these approximate points:

| Voltage | Charge |
| --- | --- |
| 4.20 V | 100% |
| 4.10 V | 90% |
| 4.00 V | 80% |
| 3.90 V | 65% |
| 3.80 V | 45% |
| 3.70 V | 25% |
| 3.60 V | 10% |
| 3.50 V | 5% |
| 3.30 V | 0% |

This is a rough LiPo discharge curve, not a coulomb counter or calibrated fuel gauge. USB-derived readings may overstate charge. The displayed 0% threshold is not a hardware protection cutoff. If better accuracy is required, investigate the clone's battery divider, an external divider or a dedicated MAX17048 fuel gauge.

## Power consumption and validation

Actual current consumption on this board is **not yet measured**. Do not interpret chip datasheet sleep figures as measured whole-board current.

With an hourly heartbeat and 12 separate contact events per day, 10-second bursts would occupy about 360 seconds per day (0.42%), excluding boot, overlap and other activity. The remaining time is nominally advertising-free idle. CPU wakeups and peripheral power still matter.

Measure current in series with the battery, USB disconnected, using a suitable fused meter range and a proper pigtail. Never connect a meter in current mode directly across the battery. Start on a range that can tolerate boot/radio peaks; verify that meter burden voltage does not cause resets.

| Test | Status |
| --- | --- |
| UF2 build and flashing | Demonstrated |
| Reenter factory bootloader | Demonstrated |
| BTHome discovery and simulated updates | Demonstrated |
| Physical contact changes | Demonstrated |
| Battery-only operation | Demonstrated |
| Internal voltage measurement | Demonstrated on one board |
| Calibration across charge range | Pending |
| Contact changes after long idle | Extended testing pending |
| Repeated hourly heartbeats | Pending verification |
| Idle current, contact open/closed | Pending measurement |
| Advertising and boot current | Pending measurement |
| Long-term battery endurance | Pending measurement |

Future power optimization should evaluate console/logging, USB/UART, tickless idle and GPIO interrupt configuration. Do not disable diagnostic facilities until there is a reliable recovery and testing workflow.

## Repository layout

```text
nrf52840-dry-contact/
├── README.md
├── .gitignore
├── CMakeLists.txt
├── INFO_UF2.TXT
├── app.overlay
├── prj.conf
├── src/
│   └── main.c
├── examples/
│   └── bthome_demo.c    # original test, if moved from src/testing.c
├── build/              # generated; ignored
└── factory-backup.uf2  # local backup; ignored
```

`CMakeLists.txt` explicitly builds `src/main.c`. The original demonstration is retained as a reference, not compiled into the application. Keep generated builds and factory binaries out of Git. If previously tracked, use `git rm --cached` (with `-r` for directories) to untrack them without deleting local files.

## Development history

- **v0.0.1:** Native BLE/BTHome proof of concept with simulated battery and toggling contact.
- **v0.0.2:** Physical P0.17 contact, both-edge interrupts, 50 ms debounce.
- **v0.0.3:** Event-driven advertising bursts, hourly heartbeat, retained-state idle.
- **v0.0.4:** Internal SAADC supply-voltage measurement and estimated charge reporting.

These are development milestones; check the local Git tags for actual tagged revisions.

## Roadmap

- Measure and optimize whole-board current consumption.
- Validate battery calibration and heartbeat reliability across multiple clone boards.
- Ensure failed ADC measurements are handled without publishing misleading initial values or preventing contact monitoring; add advertising failure recovery and boot packet-ID handling as needed.
- Add a Home Assistant last-seen watchdog and low-battery notification example.
- Pin the Zephyr revision and dependencies for reproducible builds.
- Make GPIO, heartbeat, advertising interval and calibration configurable at build time.
- Develop compact parametric OpenSCAD enclosures with configurable board, header, resistor and battery clearance.
- Consider encrypted BTHome advertising where appropriate.

## References

- [BTHome v2 format](https://bthome.io/format/)
- [Home Assistant BTHome integration](https://www.home-assistant.io/integrations/bthome/)
- [Zephyr getting started guide](https://docs.zephyrproject.org/latest/develop/getting_started/index.html)
- [Zephyr Pro Micro nRF52840 board documentation](https://docs.zephyrproject.org/latest/boards/others/promicro_nrf52840/doc/index.html)
- [SuperMini nRF52840 hardware reverse engineering](https://github.com/sasodoma/nrf52840-promicro)
- [Adafruit nRF52 UF2 bootloader](https://github.com/adafruit/Adafruit_nRF52_Bootloader)

## License

No project license has been selected yet. Third-party tools and dependencies retain their respective licenses.
