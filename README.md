# PowMr(EASUN) RWB1 ESPHome

> Unofficial community project. It is not affiliated with or endorsed by
> PowMr(EASUN), the RWB1 manufacturer or the vendor application provider.

> Status: initial stable release. Direct BLE telemetry and Wi-Fi/BLE
> coexistence are validated on the tested ESP32-C3 configuration.

![Illustrated hardware overview showing a hybrid solar inverter, an RWB1-(01-..-06, 50-..-53) dongle and an ESP32-C3 development board](docs/images/easun-rwb1-esphome-hardware.png)

*Illustrated hardware overview. Product appearance can vary between inverter,
RWB1-(01-..-06, 50-..-53) and ESP32-C3 revisions.*

[`esphome/rwb1_ble.yaml`](esphome/rwb1_ble.yaml) is the ready-to-use ESP32-C3
configuration. It discovers the
nearby RWB1 from its `SSL_` Bluetooth name, keeps one BLE connection open and
publishes the confirmed read-only telemetry block to Home Assistant. No MAC
address or inverter-control entity is required.
The integration is fully universal and ready for both single‑tracker and dual‑tracker PowMr / EASUN inverters with the RWB1-(01-..-06, 50-..-53) module.

# PowMr / EASUN RWB1-(01-..-06, 50-..-53) BLE Monitor for ESPHome & Home Assistant

A local, **read-only** component for **ESPHome (2026.11+)** that enables the retrieval of full telemetry and configuration settings from **PowMr** and **EASUN** hybrid solar inverters (such as the HVM / VM II 4.2 kW, 6.2 kW, and similar series). It connects directly via Bluetooth Low Energy (BLE) using the standard **(01-..-06, 50-..-53)** (`SSL_...`) data logger—no SUN WISE cloud or internet connection required.

## Features

- **Fully autonomous operation:** An ESP32 connects directly to the `SSL_...` BLE module, decrypts the traffic (AES-128-CBC + Base64 + Modbus RTU CRC16), and transmits the data to Home Assistant via the Native API.
- **Dual-block register polling (`0x1195–0x11A9` and `0x11AA–0x11C7`):**
- Real-time parameters for the grid, solar arrays (`PV1` and `PV2`), battery, and load. 
- Nominal specifications and current battery charge/discharge settings (Bulk, Float, Low DC Cutoff, Back to Grid, Back to Battery, Equalization, charge currents, battery type, and charging priority).
- **Smart noise filtering:** Automatically suppresses ADC-induced parasitic signals (converting values ​​`< 5.0 V` to `0.0 V`) on the `PV2` input for single-MPPT inverter models.
- **Home Assistant Energy Dashboard ready:** The configuration template includes calculated power sensors and cumulative energy meters (kWh) for solar, grid, load, and battery. - **BLE Connection Stability:** Automatic interception and reconnection during GATT timeouts, without causing the ESP-IDF stack to hang.

## Compatible Hardware

- **Inverters:** PowMr / EASUN Power (4.2 kW, 6.2 kW, etc.) equipped with an external Bluetooth/Wi-Fi module, model **RWB1-(01-..-06, 50-..-53)** (the device name broadcast over the air begins with `SSL_...`).
- **Microcontroller:** Any **ESP32** board with BLE support (tested on the **ESP32-C3 SuperMini** using the `esp-idf` framework).
- **ESPHome Version:** `2026.11.0` or later.
## Supported sensors for the `rwb1_ble` component

### 1. Real-time telemetry (`0x1195..0x11A9`)

| YAML Key | Description | Units / Format | Register |
| :--- | :--- | :--- | :--- |
| `status_code` | Inverter operating mode code | `0..6` | `0x1195` |
| `status_text` | Textual status (`Power On`, `Standby`, `Line / Grid`, `Battery`, `Bypass`, `Fault`, `Charging`) | Text | `0x1195` |
| `grid_voltage` | Grid input voltage | `V` | `0x1196` |
| `grid_frequency` | Grid frequency | `Hz` | `0x1197` |
| `pv_voltage` | Solar panel voltage `PV1` | `V` | `0x1198` |
| `pv_current` | Calculated current `PV1` (`PV Power / PV Voltage`) | `A` | calculated |
| `pv_power` | Solar panel power `PV1` | `W` | `0x1199` |
| `pv2_voltage` | Solar panel voltage `PV2` (cutoff `< 5 V`) | `V` | `0x11A3` |
| `pv2_current` | Calculated current `PV2` | `A` | calculated |
| `pv2_power` | Solar panel power `PV2` | `W` | `0x11A4` |
| `pv_total_power` | Total power `PV1 + PV2` | `W` | calculated | `W` | calculated |
| `battery_voltage` | Battery voltage | `V` | `0x119A` |
| `battery_soc` | Battery State of Charge (SOC) | `%` | `0x119B` |
| `battery_charge_current` | Battery charge current | `A` | `0x119C` |
| `battery_discharge_current` | Battery discharge current | `A` | `0x119D` |
| `output_voltage` | Inverter output voltage | `V` | `0x119E` |
| `output_frequency` | Inverter output frequency | `Hz` | `0x119F` |
| `load_apparent_power` | Load apparent power | `VA` | `0x11A0` |
| `load_active_power` | Load active power | `W` | `0x11A1` |
| `load_percent` | Inverter load percentage | `%` | `0x11A2` |
| `fault_code` | Fault/error code | `0..99` | `0x11A7` |
| `output_source_priority` | Load power source priority code | `0..3` | `0x11A8` |
| `rated_power` | Inverter rated active power | `W` | `0x11A9` |

### 2. Battery Specifications and Settings (`0x11AA..0x11C7`, Diagnostic)

| YAML Key | Description | Units / Format | Register |
| :--- | :--- | :--- | :--- |
| | `nominal_apparent_power` | Nominal apparent power | `VA` | `0x11AA` |
| `nominal_output_voltage` | Nominal output voltage | `V` | `0x11AB` |
| `nominal_output_current` | Nominal output current | `A` | `0x11AC` |
| `nominal_battery_voltage` | Nominal battery system voltage | `V` | `0x11AD` |
| `nominal_output_frequency` | Nominal output frequency | `Hz` | `0x11AF` |
| `battery_pieces` | Number of battery cells/units in series | pcs. | `0x11B1` |
| `grid_connected_switch` | Grid-feed enablement flag | `0 / 1` | `0x11B2` |
| `charger_source_priority` | Charging priority (`CSO`, `SNU`, `OSO`) | Text | `0x11B9` |
| `battery_type` | Battery type (`AGM`, `FLD`, `USE`, `LIB`, `LIB-485`) | Text | `0x11BB` |
| `max_charge_current` | Maximum total battery charge current | `A` | `0x11BD` |
| `back_to_grid_voltage` | Voltage to switch back to grid (`SBU`) | `V` | `0x11BE` |
| `max_ac_charge_current` | Maximum battery charge current from grid | `A` | `0x11BF` |
| `back_to_battery_voltage` | Voltage to switch back to battery (`SBU`) | `V` | `0x11C0` | | `float_charge_voltage` | Float charge voltage | `V` | `0x11C1` |
| `bulk_charge_voltage` | Bulk charge voltage (`Bulk / CV`) | `V` | `0x11C2` |
| `low_dc_cutoff_voltage` | Battery discharge cutoff voltage (`Low Cutoff`) | `V` | `0x11C4` |
| `equalization_voltage` | Battery equalization voltage | `V` | `0x11C5` |
| `equalization_time` | Battery equalization duration | `min` | `0x11C6` |
| `grid_connected_current_set` | Grid-feed current limit | `A` | `0x11C7` |

## Notes

- This component operates strictly in **read-only** mode, which ensures the safety of the inverter settings and the stability of the BLE session.
- Upon initial connection, the ESP32 automatically discovers the datalogger by its name prefix (`SSL_`), so there is no need to specify the MAC address manually.
## Quick start

1. In the ESPHome dashboard, create a new ESP32-C3 device. This creates the
   Wi-Fi, API and OTA values in its private `secrets.yaml`.
2. Copy `esphome/rwb1_ble.yaml` over the generated device configuration.
3. Find the RWB1 **DTU ID** in the vendor application. Depending on the app and
   version, the same identifier may be labelled **Device PN** or **Device
   Name**. Use the instructions in [How to find the DTU ID](#how-to-find-the-dtu-id),
   then add it only to the ESPHome secrets file:

   ```yaml
   rwb1_dtu_id: "YOUR_RWB1_DTU_ID"
   ```

4. Connect the ESP32-C3 by USB for the first installation and choose **Install**.
5. Place it within reliable Bluetooth range of the RWB1. The activity LED blinks
   for each request fragment and each valid response.

Do not publish `secrets.yaml`, generated build directories, ESPHome diagnostic
bundles, DTU IDs or Bluetooth addresses. The DTU ID is used locally to derive
the protocol key and is compiled into the firmware; protect firmware backups as
private data too.

The supplied example uses a two-second update interval. This cadence completed
repeated live reads on the confirmed test system. If another RWB1 revision is
unstable or Wi-Fi/Bluetooth coexistence is poor, change the substitution to
`5s`, `10s` or `30s` before assuming incompatibility.

The production example deliberately keeps BLE scanning stopped until Wi-Fi and
the native Home Assistant API are connected, then uses a low-duty-cycle passive
scan.
Wi-Fi and Bluetooth share the single-core ESP32-C3 radio; starting BLE earlier
can prevent Wi-Fi from authenticating on mesh or multi-access-point networks.
It also defaults to `wifi_output_power: 8.5dB`. This setting fixed repeated
`Auth Expired` errors on the tested ESP32-C3 while retaining reliable network
coverage. It can be overridden in `substitutions` if a different board or site
needs more transmit power.
The RWB1 is still discovered automatically, normally within a few seconds after
the API connection is established. If the last API client disconnects, scanning
is stopped again so the node can recover its network connection cleanly.

Only one local BLE client may be able to connect at a time. Close the vendor
application's Bluetooth Tool while ESPHome is connected. The RWB1's normal
Wi-Fi/cloud path is separate from this local BLE connection.

## How to find the DTU ID

The easiest and safest method is to copy it from http://solar.siseli.com or the vendor application. The
same identifier is not labelled consistently across applications: look for
**DTU ID**, **Device PN** or **Device Name**. The tested application displays
its menus in English, but translated versions may use equivalent names.

1. Open the vendor application and sign in to the account that owns the PowMr(EASUN)
   installation.
2. On the home/device screen, open the PowMr(EASUN) installation or datalogger.
3. Open **Device Information**. Depending on the application version, this may
   be reached through the information/details button or the menu in the top
   corner of the device page.
4. Locate the row labelled **DTU ID**, **Device PN** or **Device Name**.
5. Tap the copy icon beside that row. Copy the complete value without spaces,
   line breaks or added punctuation.
6. In the ESPHome dashboard, open `secrets.yaml` and add:

   ```yaml
   rwb1_dtu_id: "PASTE_THE_COMPLETE_DTU_ID_HERE"
   ```

The required value is normally a long identifier, even when the application
calls it **Device Name**. Do not use an editable friendly name or installation
nickname. It is **not** any of the following:

- the value shown on the **SN** row;
- the Bluetooth name beginning with `SSL_`;
- a Bluetooth MAC address containing colons;
- the inverter model, Wi-Fi password or account password.

The **ME → Bluetooth Tool** screen is useful for confirming that the RWB1 can be
found over Bluetooth, but it is not required to copy the DTU ID. Do not guess a
DTU ID from the `SSL_` name or from a physical label: copy the complete value
shown as **DTU ID**, **Device PN** or **Device Name** in the application.

If **Device Information**, **DTU ID**, **Device PN** or **Device Name** is not
visible, confirm that the device has been added to the signed-in account and
that the account has permission to view it. Application layouts can change;
look for **Information**, **Details** or an information icon on the device
page. Do not share screenshots of this page publicly because they may also
contain serial numbers, location and other private installation data.

If ESPHome discovers and connects to the RWB1 but repeatedly logs `Invalid RWB1
response`, re-copy the DTU ID and check for missing digits or spaces. A wrong DTU
ID derives the wrong local key, so the encrypted response cannot be decoded.

## Different ESP32-C3 boards

The tested board has a 4 MB flash and an active-low LED on GPIO8. Change
`activity_led_pin` when the board uses another pin. Remove the complete
`activity_led` block if no suitable LED is available. Do not guess pins on
boards with an RGB LED or other peripherals attached to GPIO8.

## Discovery-only diagnostic

`esphome/rwb1_ble_diagnostic.yaml` is a small read-only build with no Wi-Fi, API, OTA,
device MAC, DTU ID or control actions. It only scans for the `SSL_` name prefix
and blinks the common GPIO8 LED when advertisements are seen:

```console
esphome run esphome/rwb1_ble_diagnostic.yaml --device COM3
```

The diagnostic is useful when the final component reports that no RWB1 was
found. It does not read telemetry.
