# PowMr(EASUN) RWB1 ESPHome

> Unofficial community project. It is not affiliated with or endorsed by
> PowMr(EASUN), the RWB1 manufacturer or the vendor application provider.

> Status: stable. Direct BLE telemetry, PSA Crypto and Wi-Fi/BLE coexistence
> are validated on ESP32-C3 with ESPHome 2026.12.2 against POW-HVM4.2K-24V-E
> (single-MPPT, 24V). PV2 telemetry is not polled — see [Notes](#notes).

![Illustrated hardware overview showing a hybrid solar inverter, an RWB1-(01-..-06, 50-..-53) dongle and an ESP32-C3 development board](docs/images/easun-rwb1-esphome-hardware.png)

*Illustrated hardware overview. Product appearance can vary between inverter,
RWB1-(01-..-06, 50-..-53) and ESP32-C3 revisions.*

[`esphome/rwb1_ble.yaml`](esphome/rwb1_ble.yaml) is the ready-to-use ESP32-C3
configuration. It discovers the nearby RWB1 from its `SSL_` Bluetooth name,
keeps one BLE connection open and publishes the confirmed read-only telemetry
blocks to Home Assistant. No MAC address or inverter-control entity is
required.

Validated on **single-tracker** inverters (e.g. POW-HVM4.2K-24V-E).
PV2 sensors are exposed but currently publish `0`; dual-tracker models are
not yet validated (the `yoMY` block 4565–4584 is not polled).

# PowMr / EASUN RWB1-(01-..-06, 50-..-53) BLE Monitor for ESPHome & Home Assistant

A local, **read-only** component for **ESPHome (2026.11+)** that enables the
retrieval of telemetry and configuration settings from **PowMr** and **EASUN**
hybrid solar inverters (such as the HVM / VM II 4.2 kW, 6.2 kW, and similar
series). It connects directly via Bluetooth Low Energy (BLE) using the
standard **RWB1-(01-..-06, 50-..-53)** (`SSL_...`) data logger — no SUN WISE
cloud or internet connection required.

## Features

- **Fully autonomous operation:** An ESP32 connects directly to the `SSL_...`
  BLE module, decrypts the traffic (AES-128-CBC + Base64 + Modbus RTU CRC16),
  and transmits the data to Home Assistant via the Native API.
- **Four-block register polling with independent schedules:**
  - **PS4Z** (`0x1195–0x11A9`, 21 regs) — every `update_interval` (default 3 s):
    real-time grid, PV1, battery, and load telemetry, `status_code`,
    `fault_code`, `dual_output_turn_off_voltage`, `main_cpu_version`,
    `pv_access_flag`, `rated_power`.
  - **hlg6** (`0x11A9–0x11B0`, 8 regs) — **once after connect** (re-read on
    reconnect): nominal apparent power, output voltage/current/frequency,
    nominal battery voltage, nominal grid voltage/current.
  - **Settings** (`0x11B1–0x11C7`, 23 regs) — every 10 min: charger source
    priority (P16, CSO/SNU/OSO), output source priority (P01, USB/SUB/SBU/MKS),
    mains input range (P03, APL/UPS), battery type (P05), output set
    frequency/voltage (P09/P10), max charge currents (P02/P11), bulk/float
    charge, low-DC cutoff, equalization voltage/time/interval (P26/P27/P29/
    P31/P33/P34/P35), and the 9-flag P-menu bitmask (buzzer, LCD backlight,
    overload/overtemperature restart, beep on primary fail, auto return,
    overload→bypass, record fault code, battery equalization mode).
  - **Flags & switches** (`0x11C8–0x11D1`, 10 regs) — every 10 min: charger
    status, NTC temperature, `On Battery`, `AC Active`, `Load Enabled`,
    `PV Active`, `MPPT Charge Active`, `Mains Connected`, `PV Working`,
    `Start Balancing Immediately`, inverted `Grid Connected Switch` and
    `LED Pattern Switch`.
- **Smart noise filtering:** suppresses ADC-induced parasitic signals —
  PV input `< 5.0 V` → `0.0 V`; battery voltage `< 10.0 V` → `0.0 V`
  (handles the ~3.1 V floating-terminal noise when no battery is connected).
- **Home Assistant Energy Dashboard ready:** The configuration template
  includes calculated power sensors and cumulative energy meters (kWh) for
  solar, grid, load, and battery.
- **BLE connection stability:** always-on continuous scan (`continuous: true`)
  ensures `parse_device()` keeps firing even if the Home Assistant API client
  disconnects — no stuck-in-IDLE state after a BLE link drop. Reconnect
  backoff, per-request timeout and CRC-error protection prevent starvation of
  the fast block by bad packets.
- **PSA Crypto / ESP-IDF 6.x compatible:** uses PSA Crypto (Mbed TLS 4.x) —
  no legacy `mbedtls/aes.h` / `mbedtls/md5.h` / `mbedtls/base64.h`.

## Compatible Hardware

- **Inverters:** PowMr / EASUN Power (4.2 kW, 6.2 kW, etc.) equipped with an
  external Bluetooth/Wi-Fi module, model **RWB1-(01-..-06, 50-..-53)** (the
  device name broadcast over the air begins with `SSL_...`).
- **Microcontroller:** Any **ESP32** board with BLE support (tested on the
  **ESP32-C3 SuperMini** using the `esp-idf` framework).
- **ESPHome Version:** `2026.11.0` or later. Tested on `2026.12.2`
  (ESP-IDF 6.x, PSA Crypto). Older ESPHome with ESP-IDF 5.x also works.

## Notes

- This component operates strictly in **read-only** mode, which ensures the
  safety of the inverter settings and the stability of the BLE session.
- Upon initial connection, the ESP32 automatically discovers the datalogger by
  its name prefix (`SSL_`), so there is no need to specify the MAC address
  manually.
- **PV2 is not polled.** The `yoMY` block (4565–4584) is not in the poll
  schedule; PV2 sensors publish `0` unconditionally. Dual-tracker inverters
  are not currently validated — extending the schedule to include `yoMY` is
  a separate task.
- **Registers 4529–4534** are undocumented in the register map v5.1. 4529 is
  empirically treated as `battery_pieces`; 4530–4534 are read but ignored
  (logged as `RAW` on DEBUG).

## Quick start

1. In the ESPHome dashboard, create a new ESP32-C3 device. This creates the
   Wi-Fi, API and OTA values in its private `secrets.yaml`.
2. Copy `esphome/rwb1_ble.yaml` over the generated device configuration.
3. Find the RWB1 **DTU ID** in the vendor application. Depending on the app
   and version, the same identifier may be labelled **Device PN** or **Device
   Name**. Use the instructions in [How to find the DTU ID](#how-to-find-the-dtu-id),
   then add it only to the ESPHome secrets file:

   ```yaml
   rwb1_dtu_id: "YOUR_RWB1_DTU_ID"
