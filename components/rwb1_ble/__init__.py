# -*- coding: utf-8 -*-
"""Read-only EASUN RWB1 Bluetooth telemetry component."""

import logging
import os

import esphome.codegen as cg
from esphome.components import (
    esp32_ble,
    esp32_ble_client,
    esp32_ble_tracker,
    sensor,
    text_sensor,
    binary_sensor,
)
from esphome.components.esp32_ble import BTLoggers
import esphome.config_validation as cv
from esphome.const import (
    CONF_ID,
    CONF_UPDATE_INTERVAL,
    DEVICE_CLASS_APPARENT_POWER,
    DEVICE_CLASS_BATTERY,
    DEVICE_CLASS_CURRENT,
    DEVICE_CLASS_DURATION,
    DEVICE_CLASS_FREQUENCY,
    DEVICE_CLASS_POWER,
    DEVICE_CLASS_TEMPERATURE,
    DEVICE_CLASS_VOLTAGE,
    ENTITY_CATEGORY_DIAGNOSTIC,
    STATE_CLASS_MEASUREMENT,
    UNIT_AMPERE,
    UNIT_CELSIUS,
    UNIT_HERTZ,
    UNIT_MINUTE,
    UNIT_PERCENT,
    UNIT_VOLT,
    UNIT_WATT,
)
from esphome import pins

_LOGGER = logging.getLogger(__name__)

AUTO_LOAD = ["esp32_ble", "esp32_ble_client", "sensor", "text_sensor", "binary_sensor"]
DEPENDENCIES = ["esp32", "esp32_ble_tracker"]
CODEOWNERS = []

# --- top-level config keys ---
CONF_DTU_ID = "dtu_id"
CONF_ACTIVITY_LED = "activity_led"
CONF_ENABLE_PV2 = "enable_pv2"
CONF_DEBUG_DUMP = "debug_dump"

# --- numeric sensor keys ---
CONF_STATUS_CODE = "status_code"
CONF_GRID_VOLTAGE = "grid_voltage"
CONF_GRID_FREQUENCY = "grid_frequency"
CONF_PV_VOLTAGE = "pv_voltage"
CONF_PV_CURRENT = "pv_current"
CONF_PV_POWER = "pv_power"
CONF_PV2_VOLTAGE = "pv2_voltage"
CONF_PV2_CURRENT = "pv2_current"
CONF_PV2_POWER = "pv2_power"
CONF_PV_TOTAL_POWER = "pv_total_power"
CONF_BATTERY_VOLTAGE = "battery_voltage"
CONF_BATTERY_SOC = "battery_soc"
CONF_BATTERY_CHARGE_CURRENT = "battery_charge_current"
CONF_BATTERY_DISCHARGE_CURRENT = "battery_discharge_current"
CONF_NOMINAL_BATTERY_VOLTAGE = "nominal_battery_voltage"
CONF_MAX_CHARGE_CURRENT = "max_charge_current"
CONF_MAX_AC_CHARGE_CURRENT = "max_ac_charge_current"
CONF_BACK_TO_GRID_VOLTAGE = "back_to_grid_voltage"
CONF_BACK_TO_BATTERY_VOLTAGE = "back_to_battery_voltage"
CONF_FLOAT_CHARGE_VOLTAGE = "float_charge_voltage"
CONF_BULK_CHARGE_VOLTAGE = "bulk_charge_voltage"
CONF_LOW_DC_CUTOFF_VOLTAGE = "low_dc_cutoff_voltage"
CONF_EQUALIZATION_VOLTAGE = "equalization_voltage"
CONF_EQUALIZATION_TIME = "equalization_time"
CONF_OUTPUT_VOLTAGE = "output_voltage"
CONF_OUTPUT_FREQUENCY = "output_frequency"
CONF_LOAD_APPARENT_POWER = "load_apparent_power"
CONF_LOAD_ACTIVE_POWER = "load_active_power"
CONF_LOAD_PERCENT = "load_percent"
CONF_INVERTER_TEMPERATURE = "inverter_temperature"
CONF_DC_TEMPERATURE = "dc_temperature"
CONF_FAULT_CODE = "fault_code"
CONF_OUTPUT_SOURCE_PRIORITY = "output_source_priority"
CONF_RATED_POWER = "rated_power"
CONF_NOMINAL_OUTPUT_VOLTAGE = "nominal_output_voltage"
CONF_NOMINAL_OUTPUT_CURRENT = "nominal_output_current"
CONF_NOMINAL_OUTPUT_FREQUENCY = "nominal_output_frequency"
CONF_NOMINAL_APPARENT_POWER = "nominal_apparent_power"
CONF_NOMINAL_GRID_VOLTAGE = "nominal_grid_voltage"
CONF_NOMINAL_GRID_CURRENT = "nominal_grid_current"
CONF_GRID_CONNECTED_SWITCH = "grid_connected_switch"
CONF_EQUALIZATION_INTERVAL = "equalization_interval"
CONF_EQUALIZATION_TIMEOUT = "equalization_timeout"
CONF_OUTPUT_VOLTAGE_SETTING = "output_voltage_setting"

# --- text sensor keys ---
CONF_STATUS_TEXT = "status_text"
CONF_BATTERY_TYPE = "battery_type"
CONF_CHARGER_SOURCE_PRIORITY = "charger_source_priority"
CONF_OUTPUT_SOURCE_PRIORITY_TEXT = "output_source_priority_text"
CONF_CHARGER_STATUS = "charger_status"
CONF_FAULT_DESCRIPTION = "fault_description"
CONF_AC_INPUT_RANGE = "ac_input_range"
CONF_OUTPUT_FREQ_SETTING = "output_freq_setting"

# --- binary sensor keys ---
CONF_BINARY_ON_BATTERY = "binary_on_battery"
CONF_BINARY_AC_ACTIVE = "binary_ac_active"
CONF_BINARY_LOAD_ENABLED = "binary_load_enabled"
CONF_BINARY_GRID_RELAY = "binary_grid_relay"
CONF_BINARY_CHARGER_SOURCE = "binary_charger_source"

rwb1_ns = cg.esphome_ns.namespace("rwb1_ble")
RWB1BLE = rwb1_ns.class_("RWB1BLE", esp32_ble_client.BLEClientBase)


def measurement(unit, device_class=None, accuracy_decimals=0):
    kwargs = dict(
        unit_of_measurement=unit,
        accuracy_decimals=accuracy_decimals,
        state_class=STATE_CLASS_MEASUREMENT,
    )
    if device_class is not None:
        kwargs["device_class"] = device_class
    return sensor.sensor_schema(**kwargs)


def diag_sensor(unit, device_class=None, accuracy_decimals=0):
    kwargs = dict(
        unit_of_measurement=unit,
        accuracy_decimals=accuracy_decimals,
        entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
    )
    if device_class is not None:
        kwargs["device_class"] = device_class
    return sensor.sensor_schema(**kwargs)


SENSORS = {
    CONF_STATUS_CODE: (
        sensor.sensor_schema(accuracy_decimals=0, entity_category=ENTITY_CATEGORY_DIAGNOSTIC),
        "set_status_sensor",
    ),
    CONF_GRID_VOLTAGE: (measurement(UNIT_VOLT, DEVICE_CLASS_VOLTAGE, 1), "set_grid_voltage_sensor"),
    CONF_GRID_FREQUENCY: (measurement(UNIT_HERTZ, DEVICE_CLASS_FREQUENCY, 1), "set_grid_frequency_sensor"),
    CONF_PV_VOLTAGE: (measurement(UNIT_VOLT, DEVICE_CLASS_VOLTAGE, 1), "set_pv_voltage_sensor"),
    CONF_PV_CURRENT: (measurement(UNIT_AMPERE, DEVICE_CLASS_CURRENT, 1), "set_pv_current_sensor"),
    CONF_PV_POWER: (measurement(UNIT_WATT, DEVICE_CLASS_POWER), "set_pv_power_sensor"),
    CONF_PV2_VOLTAGE: (measurement(UNIT_VOLT, DEVICE_CLASS_VOLTAGE, 1), "set_pv2_voltage_sensor"),
    CONF_PV2_CURRENT: (measurement(UNIT_AMPERE, DEVICE_CLASS_CURRENT, 1), "set_pv2_current_sensor"),
    CONF_PV2_POWER: (measurement(UNIT_WATT, DEVICE_CLASS_POWER), "set_pv2_power_sensor"),
    CONF_PV_TOTAL_POWER: (measurement(UNIT_WATT, DEVICE_CLASS_POWER), "set_pv_total_power_sensor"),
    CONF_BATTERY_VOLTAGE: (measurement(UNIT_VOLT, DEVICE_CLASS_VOLTAGE, 1), "set_battery_voltage_sensor"),
    CONF_BATTERY_SOC: (measurement(UNIT_PERCENT, DEVICE_CLASS_BATTERY), "set_battery_soc_sensor"),
    CONF_BATTERY_CHARGE_CURRENT: (
        measurement(UNIT_AMPERE, DEVICE_CLASS_CURRENT),
        "set_battery_charge_current_sensor",
    ),
    CONF_BATTERY_DISCHARGE_CURRENT: (
        measurement(UNIT_AMPERE, DEVICE_CLASS_CURRENT),
        "set_battery_discharge_current_sensor",
    ),
    CONF_NOMINAL_BATTERY_VOLTAGE: (
        diag_sensor(UNIT_VOLT, DEVICE_CLASS_VOLTAGE, 1),
        "set_nominal_battery_voltage_sensor",
    ),
    CONF_MAX_CHARGE_CURRENT: (
        diag_sensor(UNIT_AMPERE, DEVICE_CLASS_CURRENT, 0),
        "set_max_charge_current_sensor",
    ),
    CONF_MAX_AC_CHARGE_CURRENT: (
        diag_sensor(UNIT_AMPERE, DEVICE_CLASS_CURRENT, 0),
        "set_max_ac_charge_current_sensor",
    ),
    CONF_BACK_TO_GRID_VOLTAGE: (
        diag_sensor(UNIT_VOLT, DEVICE_CLASS_VOLTAGE, 1),
        "set_back_to_grid_voltage_sensor",
    ),
    CONF_BACK_TO_BATTERY_VOLTAGE: (
        diag_sensor(UNIT_VOLT, DEVICE_CLASS_VOLTAGE, 1),
        "set_back_to_battery_voltage_sensor",
    ),
    CONF_FLOAT_CHARGE_VOLTAGE: (
        diag_sensor(UNIT_VOLT, DEVICE_CLASS_VOLTAGE, 1),
        "set_float_charge_voltage_sensor",
    ),
    CONF_BULK_CHARGE_VOLTAGE: (
        diag_sensor(UNIT_VOLT, DEVICE_CLASS_VOLTAGE, 1),
        "set_bulk_charge_voltage_sensor",
    ),
    CONF_LOW_DC_CUTOFF_VOLTAGE: (
        diag_sensor(UNIT_VOLT, DEVICE_CLASS_VOLTAGE, 1),
        "set_low_dc_cutoff_voltage_sensor",
    ),
    CONF_EQUALIZATION_VOLTAGE: (
        diag_sensor(UNIT_VOLT, DEVICE_CLASS_VOLTAGE, 1),
        "set_equalization_voltage_sensor",
    ),
    CONF_EQUALIZATION_TIME: (
        diag_sensor(UNIT_MINUTE, DEVICE_CLASS_DURATION, 0),
        "set_equalization_time_sensor",
    ),
    CONF_OUTPUT_VOLTAGE: (measurement(UNIT_VOLT, DEVICE_CLASS_VOLTAGE, 1), "set_output_voltage_sensor"),
    CONF_OUTPUT_FREQUENCY: (measurement(UNIT_HERTZ, DEVICE_CLASS_FREQUENCY, 1), "set_output_frequency_sensor"),
    CONF_LOAD_APPARENT_POWER: (
        measurement("VA", DEVICE_CLASS_APPARENT_POWER),
        "set_load_apparent_power_sensor",
    ),
    CONF_LOAD_ACTIVE_POWER: (measurement(UNIT_WATT, DEVICE_CLASS_POWER), "set_load_active_power_sensor"),
    CONF_LOAD_PERCENT: (measurement(UNIT_PERCENT), "set_load_percent_sensor"),
    CONF_INVERTER_TEMPERATURE: (
        measurement(UNIT_CELSIUS, DEVICE_CLASS_TEMPERATURE, 1),
        "set_inverter_temperature_sensor",
    ),
    CONF_DC_TEMPERATURE: (
        measurement(UNIT_CELSIUS, DEVICE_CLASS_TEMPERATURE, 1),
        "set_dc_temperature_sensor",
    ),
    CONF_FAULT_CODE: (
        sensor.sensor_schema(accuracy_decimals=0, entity_category=ENTITY_CATEGORY_DIAGNOSTIC),
        "set_fault_code_sensor",
    ),
    CONF_OUTPUT_SOURCE_PRIORITY: (
        sensor.sensor_schema(accuracy_decimals=0, entity_category=ENTITY_CATEGORY_DIAGNOSTIC),
        "set_output_source_priority_sensor",
    ),
    CONF_RATED_POWER: (measurement(UNIT_WATT, DEVICE_CLASS_POWER), "set_rated_power_sensor"),
    CONF_NOMINAL_OUTPUT_VOLTAGE: (
        diag_sensor(UNIT_VOLT, DEVICE_CLASS_VOLTAGE, 1),
        "set_nominal_output_voltage_sensor",
    ),
    CONF_NOMINAL_OUTPUT_CURRENT: (
        diag_sensor(UNIT_AMPERE, DEVICE_CLASS_CURRENT, 1),
        "set_nominal_output_current_sensor",
    ),
    CONF_NOMINAL_OUTPUT_FREQUENCY: (
        diag_sensor(UNIT_HERTZ, DEVICE_CLASS_FREQUENCY, 1),
        "set_nominal_output_frequency_sensor",
    ),
    CONF_NOMINAL_APPARENT_POWER: (
        diag_sensor("VA", DEVICE_CLASS_APPARENT_POWER, 0),
        "set_nominal_apparent_power_sensor",
    ),
    CONF_NOMINAL_GRID_VOLTAGE: (
        diag_sensor(UNIT_VOLT, DEVICE_CLASS_VOLTAGE, 1),
        "set_nominal_grid_voltage_sensor",
    ),
    CONF_NOMINAL_GRID_CURRENT: (
        diag_sensor(UNIT_AMPERE, DEVICE_CLASS_CURRENT, 1),
        "set_nominal_grid_current_sensor",
    ),
    CONF_GRID_CONNECTED_SWITCH: (
        sensor.sensor_schema(accuracy_decimals=0, entity_category=ENTITY_CATEGORY_DIAGNOSTIC),
        "set_grid_connected_switch_sensor",
    ),
    CONF_EQUALIZATION_INTERVAL: (diag_sensor("d", None, 0), "set_equalization_interval_sensor"),
    CONF_EQUALIZATION_TIMEOUT: (
        diag_sensor(UNIT_MINUTE, DEVICE_CLASS_DURATION, 0),
        "set_equalization_timeout_sensor",
    ),
    CONF_OUTPUT_VOLTAGE_SETTING: (
        measurement(UNIT_VOLT, DEVICE_CLASS_VOLTAGE, 0),
        "set_output_voltage_setting_sensor",
    ),
}


def validate_identity(config):
    has_dtu = CONF_DTU_ID in config
    has_env = bool(os.environ.get("RWB1_AES_KEY_HEX"))
    if not has_dtu and not has_env:
        raise cv.Invalid(
            "either dtu_id must be set or RWB1_AES_KEY_HEX environment variable must be provided"
        )
    if has_dtu and has_env:
        _LOGGER.warning(
            "Both dtu_id and RWB1_AES_KEY_HEX are set; dtu_id takes precedence, "
            "RWB1_AES_KEY_HEX is ignored"
        )
    return config


def validate_update_interval(value):
    interval = cv.positive_time_period_milliseconds(value)
    if interval.total_milliseconds < 2000:
        raise cv.Invalid("minimum update_interval: 2s")
    return interval


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(RWB1BLE),
            cv.Optional(CONF_DTU_ID): cv.All(cv.string_strict, cv.Length(min=4, max=64)),
            cv.Optional(CONF_UPDATE_INTERVAL, default="30s"): validate_update_interval,
            cv.Optional(CONF_ENABLE_PV2, default=False): cv.boolean,
            cv.Optional(CONF_DEBUG_DUMP, default=False): cv.boolean,
            cv.Optional(CONF_ACTIVITY_LED): pins.gpio_output_pin_schema,
            # text sensors
            cv.Optional(CONF_STATUS_TEXT): text_sensor.text_sensor_schema(),
            cv.Optional(CONF_OUTPUT_SOURCE_PRIORITY_TEXT): text_sensor.text_sensor_schema(),
            cv.Optional(CONF_BATTERY_TYPE): text_sensor.text_sensor_schema(
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC
            ),
            cv.Optional(CONF_CHARGER_SOURCE_PRIORITY): text_sensor.text_sensor_schema(
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC
            ),
            cv.Optional(CONF_CHARGER_STATUS): text_sensor.text_sensor_schema(
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC
            ),
            cv.Optional(CONF_FAULT_DESCRIPTION): text_sensor.text_sensor_schema(
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC
            ),
            cv.Optional(CONF_AC_INPUT_RANGE): text_sensor.text_sensor_schema(
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC
            ),
            cv.Optional(CONF_OUTPUT_FREQ_SETTING): text_sensor.text_sensor_schema(
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC
            ),
            # binary sensors
            cv.Optional(CONF_BINARY_ON_BATTERY): binary_sensor.binary_sensor_schema(
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC
            ),
            cv.Optional(CONF_BINARY_AC_ACTIVE): binary_sensor.binary_sensor_schema(
                device_class=DEVICE_CLASS_POWER
            ),
            cv.Optional(CONF_BINARY_LOAD_ENABLED): binary_sensor.binary_sensor_schema(
                device_class=DEVICE_CLASS_POWER
            ),
            cv.Optional(CONF_BINARY_GRID_RELAY): binary_sensor.binary_sensor_schema(
                device_class=DEVICE_CLASS_POWER,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            cv.Optional(CONF_BINARY_CHARGER_SOURCE): binary_sensor.binary_sensor_schema(
                device_class=DEVICE_CLASS_POWER,
                entity_category=ENTITY_CATEGORY_DIAGNOSTIC,
            ),
            # numeric sensors
            **{cv.Optional(key): schema for key, (schema, _setter) in SENSORS.items()},
        }
    )
    .extend(cv.COMPONENT_SCHEMA)
    .extend(esp32_ble_tracker.ESP_BLE_DEVICE_SCHEMA),
    validate_identity,
    esp32_ble.consume_connection_slots(1, "rwb1_ble"),
)


async def to_code(config):
    esp32_ble.register_bt_logger(BTLoggers.GATT)
    cg.add_define("USE_ESP32_BLE_UUID")

    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await esp32_ble_tracker.register_client(var, config)

    if CONF_DTU_ID in config:
        cg.add(var.set_dtu_id(config[CONF_DTU_ID]))
    else:
        cg.add(var.set_key_hex(os.environ["RWB1_AES_KEY_HEX"]))
    cg.add(var.set_update_interval(config[CONF_UPDATE_INTERVAL]))
    cg.add(var.set_pv2_enabled(config[CONF_ENABLE_PV2]))
    cg.add(var.set_debug_dump(config[CONF_DEBUG_DUMP]))
    cg.add(var.set_auto_connect(True))

    if CONF_ACTIVITY_LED in config:
        pin = await cg.gpio_pin_expression(config[CONF_ACTIVITY_LED])
        cg.add(var.set_activity_led(pin))

    # text sensors
    if CONF_STATUS_TEXT in config:
        sens = await text_sensor.new_text_sensor(config[CONF_STATUS_TEXT])
        cg.add(var.set_status_text_sensor(sens))
    if CONF_OUTPUT_SOURCE_PRIORITY_TEXT in config:
        sens = await text_sensor.new_text_sensor(config[CONF_OUTPUT_SOURCE_PRIORITY_TEXT])
        cg.add(var.set_output_source_priority_text_sensor(sens))
    if CONF_BATTERY_TYPE in config:
        sens = await text_sensor.new_text_sensor(config[CONF_BATTERY_TYPE])
        cg.add(var.set_battery_type_sensor(sens))
    if CONF_CHARGER_SOURCE_PRIORITY in config:
        sens = await text_sensor.new_text_sensor(config[CONF_CHARGER_SOURCE_PRIORITY])
        cg.add(var.set_charger_source_priority_sensor(sens))
    if CONF_CHARGER_STATUS in config:
        sens = await text_sensor.new_text_sensor(config[CONF_CHARGER_STATUS])
        cg.add(var.set_charger_status_sensor(sens))
    if CONF_FAULT_DESCRIPTION in config:
        sens = await text_sensor.new_text_sensor(config[CONF_FAULT_DESCRIPTION])
        cg.add(var.set_fault_description_sensor(sens))
    if CONF_AC_INPUT_RANGE in config:
        sens = await text_sensor.new_text_sensor(config[CONF_AC_INPUT_RANGE])
        cg.add(var.set_ac_input_range_sensor(sens))
    if CONF_OUTPUT_FREQ_SETTING in config:
        sens = await text_sensor.new_text_sensor(config[CONF_OUTPUT_FREQ_SETTING])
        cg.add(var.set_output_freq_setting_sensor(sens))

    # binary sensors
    if CONF_BINARY_ON_BATTERY in config:
        sens = await binary_sensor.new_binary_sensor(config[CONF_BINARY_ON_BATTERY])
        cg.add(var.set_binary_on_battery_sensor(sens))
    if CONF_BINARY_AC_ACTIVE in config:
        sens = await binary_sensor.new_binary_sensor(config[CONF_BINARY_AC_ACTIVE])
        cg.add(var.set_binary_ac_active_sensor(sens))
    if CONF_BINARY_LOAD_ENABLED in config:
        sens = await binary_sensor.new_binary_sensor(config[CONF_BINARY_LOAD_ENABLED])
        cg.add(var.set_binary_load_enabled_sensor(sens))
    if CONF_BINARY_GRID_RELAY in config:
        sens = await binary_sensor.new_binary_sensor(config[CONF_BINARY_GRID_RELAY])
        cg.add(var.set_binary_grid_relay_sensor(sens))
    if CONF_BINARY_CHARGER_SOURCE in config:
        sens = await binary_sensor.new_binary_sensor(config[CONF_BINARY_CHARGER_SOURCE])
        cg.add(var.set_binary_charger_source_sensor(sens))

    # numeric sensors
    for key, (_schema, setter) in SENSORS.items():
        if key in config:
            sens = await sensor.new_sensor(config[key])
            cg.add(getattr(var, setter)(sens))