#pragma once

#include "esphome/components/esp32_ble_client/ble_client_base.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/core/component.h"
#include "esphome/core/gpio.h"

#include <array>
#include <string>
#include <vector>

#include <psa/crypto.h>

namespace esphome::rwb1_ble {

namespace espbt = esphome::esp32_ble_tracker;

// 0: 4501-4521 operational (continuous)
// 1: 4522-4551 passport/config (once per connection)
// 2: 4552-4557 status/flags/temperature (continuous)
// 3: 4529-4530 fault code + grid relay (continuous)
// 4: 4563-4564 PV2 (continuous, optional via enable_pv2)
static constexpr size_t POLL_BLOCK_COUNT = 5;

class RWB1BLE : public esp32_ble_client::BLEClientBase {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  bool parse_device(const espbt::ESPBTDevice &device) override;
  bool gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
                           esp_ble_gattc_cb_param_t *param) override;

  // --- configuration ---
  void set_dtu_id(const std::string &dtu_id) { this->dtu_id_ = dtu_id; }
  void set_key_hex(const std::string &key_hex);
  void set_update_interval(uint32_t interval) { this->update_interval_ = interval; }
  void set_pv2_enabled(bool enabled) { this->pv2_enabled_ = enabled; }
  void set_activity_led(InternalGPIOPin *pin) { this->activity_led_ = pin; }
  void set_debug_dump(bool v) { this->debug_dump_ = v; }

  // --- numeric sensors ---
  void set_status_sensor(sensor::Sensor *s) { this->status_sensor_ = s; }
  void set_grid_voltage_sensor(sensor::Sensor *s) { this->grid_voltage_sensor_ = s; }
  void set_grid_frequency_sensor(sensor::Sensor *s) { this->grid_frequency_sensor_ = s; }
  void set_pv_voltage_sensor(sensor::Sensor *s) { this->pv_voltage_sensor_ = s; }
  void set_pv_current_sensor(sensor::Sensor *s) { this->pv_current_sensor_ = s; }
  void set_pv_power_sensor(sensor::Sensor *s) { this->pv_power_sensor_ = s; }
  void set_pv2_voltage_sensor(sensor::Sensor *s) { this->pv2_voltage_sensor_ = s; }
  void set_pv2_current_sensor(sensor::Sensor *s) { this->pv2_current_sensor_ = s; }
  void set_pv2_power_sensor(sensor::Sensor *s) { this->pv2_power_sensor_ = s; }
  void set_pv_total_power_sensor(sensor::Sensor *s) { this->pv_total_power_sensor_ = s; }
  void set_battery_voltage_sensor(sensor::Sensor *s) { this->battery_voltage_sensor_ = s; }
  void set_battery_soc_sensor(sensor::Sensor *s) { this->battery_soc_sensor_ = s; }
  void set_battery_charge_current_sensor(sensor::Sensor *s) { this->battery_charge_current_sensor_ = s; }
  void set_battery_discharge_current_sensor(sensor::Sensor *s) { this->battery_discharge_current_sensor_ = s; }
  void set_nominal_battery_voltage_sensor(sensor::Sensor *s) { this->nominal_battery_voltage_sensor_ = s; }
  void set_max_charge_current_sensor(sensor::Sensor *s) { this->max_charge_current_sensor_ = s; }
  void set_max_ac_charge_current_sensor(sensor::Sensor *s) { this->max_ac_charge_current_sensor_ = s; }
  void set_back_to_grid_voltage_sensor(sensor::Sensor *s) { this->back_to_grid_voltage_sensor_ = s; }
  void set_back_to_battery_voltage_sensor(sensor::Sensor *s) { this->back_to_battery_voltage_sensor_ = s; }
  void set_float_charge_voltage_sensor(sensor::Sensor *s) { this->float_charge_voltage_sensor_ = s; }
  void set_bulk_charge_voltage_sensor(sensor::Sensor *s) { this->bulk_charge_voltage_sensor_ = s; }
  void set_low_dc_cutoff_voltage_sensor(sensor::Sensor *s) { this->low_dc_cutoff_voltage_sensor_ = s; }
  void set_equalization_voltage_sensor(sensor::Sensor *s) { this->equalization_voltage_sensor_ = s; }
  void set_equalization_time_sensor(sensor::Sensor *s) { this->equalization_time_sensor_ = s; }
  void set_output_voltage_sensor(sensor::Sensor *s) { this->output_voltage_sensor_ = s; }
  void set_output_frequency_sensor(sensor::Sensor *s) { this->output_frequency_sensor_ = s; }
  void set_load_apparent_power_sensor(sensor::Sensor *s) { this->load_apparent_power_sensor_ = s; }
  void set_load_active_power_sensor(sensor::Sensor *s) { this->load_active_power_sensor_ = s; }
  void set_load_percent_sensor(sensor::Sensor *s) { this->load_percent_sensor_ = s; }
  void set_inverter_temperature_sensor(sensor::Sensor *s) { this->inverter_temperature_sensor_ = s; }
  void set_dc_temperature_sensor(sensor::Sensor *s) { this->dc_temperature_sensor_ = s; }
  void set_fault_code_sensor(sensor::Sensor *s) { this->fault_code_sensor_ = s; }
  void set_output_source_priority_sensor(sensor::Sensor *s) { this->output_source_priority_sensor_ = s; }
  void set_rated_power_sensor(sensor::Sensor *s) { this->rated_power_sensor_ = s; }
  void set_nominal_output_voltage_sensor(sensor::Sensor *s) { this->nominal_output_voltage_sensor_ = s; }
  void set_nominal_output_current_sensor(sensor::Sensor *s) { this->nominal_output_current_sensor_ = s; }
  void set_nominal_output_frequency_sensor(sensor::Sensor *s) { this->nominal_output_frequency_sensor_ = s; }
  void set_nominal_apparent_power_sensor(sensor::Sensor *s) { this->nominal_apparent_power_sensor_ = s; }
  void set_nominal_grid_voltage_sensor(sensor::Sensor *s) { this->nominal_grid_voltage_sensor_ = s; }
  void set_nominal_grid_current_sensor(sensor::Sensor *s) { this->nominal_grid_current_sensor_ = s; }
  void set_grid_connected_switch_sensor(sensor::Sensor *s) { this->grid_connected_switch_sensor_ = s; }
  void set_equalization_interval_sensor(sensor::Sensor *s) { this->equalization_interval_sensor_ = s; }
  void set_equalization_timeout_sensor(sensor::Sensor *s) { this->equalization_timeout_sensor_ = s; }
  void set_output_voltage_setting_sensor(sensor::Sensor *s) { this->output_voltage_setting_sensor_ = s; }

  // --- text sensors ---
  void set_status_text_sensor(text_sensor::TextSensor *s) { this->status_text_sensor_ = s; }
  void set_battery_type_sensor(text_sensor::TextSensor *s) { this->battery_type_sensor_ = s; }
  void set_charger_source_priority_sensor(text_sensor::TextSensor *s) { this->charger_source_priority_sensor_ = s; }
  void set_output_source_priority_text_sensor(text_sensor::TextSensor *s) { this->output_source_priority_text_sensor_ = s; }
  void set_charger_status_sensor(text_sensor::TextSensor *s) { this->charger_status_sensor_ = s; }
  void set_fault_description_sensor(text_sensor::TextSensor *s) { this->fault_description_sensor_ = s; }
  void set_ac_input_range_sensor(text_sensor::TextSensor *s) { this->ac_input_range_sensor_ = s; }
  void set_output_freq_setting_sensor(text_sensor::TextSensor *s) { this->output_freq_setting_sensor_ = s; }

  // --- binary sensors ---
  void set_binary_on_battery_sensor(binary_sensor::BinarySensor *s) { this->binary_on_battery_sensor_ = s; }
  void set_binary_ac_active_sensor(binary_sensor::BinarySensor *s) { this->binary_ac_active_sensor_ = s; }
  void set_binary_load_enabled_sensor(binary_sensor::BinarySensor *s) { this->binary_load_enabled_sensor_ = s; }
  void set_binary_grid_relay_sensor(binary_sensor::BinarySensor *s) { this->binary_grid_relay_sensor_ = s; }
  void set_binary_charger_source_sensor(binary_sensor::BinarySensor *s) { this->binary_charger_source_sensor_ = s; }

 protected:
  enum class DecryptResult : uint8_t { OK, STALE_CMD_NO, FAILED };

  // PSA key handle for AES-CBC (imported once in setup() from MD5(dtu_id + "SEC_")).
  psa_key_id_t key_id_{0};

  bool prepare_request_();
  void send_next_fragment_();
  void fail_current_poll_();
  void consume_fragment_(const uint8_t *data, size_t length);
  DecryptResult decrypt_response_(const std::vector<uint8_t> &message, std::vector<uint8_t> &frame);
  bool publish_modbus_(const std::vector<uint8_t> &frame);
  void blink_activity_();

  static std::string status_code_to_string_(uint16_t code);
  static std::string battery_type_to_string_(uint16_t code);
  static std::string charger_priority_to_string_(uint16_t code);
  static std::string charger_status_to_string_(uint16_t code);
  static std::string output_source_priority_to_string_(uint16_t code);
  static std::string fault_code_to_string_(uint16_t code);
  static std::string ac_input_range_to_string_(uint16_t code);
  static std::string output_freq_setting_to_string_(uint16_t code);
  static uint16_t crc16_modbus_(const uint8_t *data, size_t length);
  static bool hex_to_bytes_(const std::string &hex, std::vector<uint8_t> &out);

  void publish_block_4501_(const uint16_t *w, size_t count);
  void publish_block_4522_(const uint16_t *w, size_t count);
  void publish_block_4552_(const uint16_t *w, size_t count);
  void publish_block_4529_(const uint16_t *w, size_t count);
  void publish_block_4563_(const uint16_t *w, size_t count);

  std::string dtu_id_;
  std::array<uint8_t, 16> key_{};
  bool key_configured_{false};
  bool key_hex_requested_{false};
  uint32_t update_interval_{30000};
  uint32_t last_poll_{0};
  uint32_t channel_ready_at_{0};
  uint32_t request_started_{0};
  uint32_t last_connect_attempt_{0};
  uint32_t last_tx_ms_{0};
  uint16_t write_handle_{0};
  uint16_t notify_handle_{0};
  esp_gatt_write_type_t write_type_{ESP_GATT_WRITE_TYPE_RSP};
  bool notify_registered_{false};
  bool request_pending_{false};
  bool pv2_enabled_{false};
  bool debug_dump_{false};
  uint8_t debug_block_index_{0};
  uint16_t current_block_start_{0};
  uint8_t timeout_count_{0};
  uint8_t poll_block_index_{0};
  uint8_t current_block_idx_{0};
  std::array<bool, POLL_BLOCK_COUNT> block_done_{};
  std::array<uint8_t, POLL_BLOCK_COUNT> block_attempts_{};
  std::array<char, 5> current_cmd_no_{};
  bool cmd_no_echo_warned_{false};

  std::vector<std::vector<uint8_t>> tx_fragments_;
  size_t tx_index_{0};
  uint8_t rx_total_{0};
  std::vector<std::vector<uint8_t>> rx_fragments_;

  InternalGPIOPin *activity_led_{nullptr};

  sensor::Sensor *status_sensor_{nullptr};
  text_sensor::TextSensor *status_text_sensor_{nullptr};
  sensor::Sensor *grid_voltage_sensor_{nullptr};
  sensor::Sensor *grid_frequency_sensor_{nullptr};
  sensor::Sensor *pv_voltage_sensor_{nullptr};
  sensor::Sensor *pv_current_sensor_{nullptr};
  sensor::Sensor *pv_power_sensor_{nullptr};
  sensor::Sensor *pv2_voltage_sensor_{nullptr};
  sensor::Sensor *pv2_current_sensor_{nullptr};
  sensor::Sensor *pv2_power_sensor_{nullptr};
  sensor::Sensor *pv_total_power_sensor_{nullptr};
  sensor::Sensor *battery_voltage_sensor_{nullptr};
  sensor::Sensor *battery_soc_sensor_{nullptr};
  sensor::Sensor *battery_charge_current_sensor_{nullptr};
  sensor::Sensor *battery_discharge_current_sensor_{nullptr};
  text_sensor::TextSensor *battery_type_sensor_{nullptr};
  sensor::Sensor *nominal_battery_voltage_sensor_{nullptr};
  text_sensor::TextSensor *charger_source_priority_sensor_{nullptr};
  sensor::Sensor *max_charge_current_sensor_{nullptr};
  sensor::Sensor *max_ac_charge_current_sensor_{nullptr};
  sensor::Sensor *back_to_grid_voltage_sensor_{nullptr};
  sensor::Sensor *back_to_battery_voltage_sensor_{nullptr};
  sensor::Sensor *float_charge_voltage_sensor_{nullptr};
  sensor::Sensor *bulk_charge_voltage_sensor_{nullptr};
  sensor::Sensor *low_dc_cutoff_voltage_sensor_{nullptr};
  sensor::Sensor *equalization_voltage_sensor_{nullptr};
  sensor::Sensor *equalization_time_sensor_{nullptr};
  sensor::Sensor *output_voltage_sensor_{nullptr};
  sensor::Sensor *output_frequency_sensor_{nullptr};
  sensor::Sensor *load_apparent_power_sensor_{nullptr};
  sensor::Sensor *load_active_power_sensor_{nullptr};
  sensor::Sensor *load_percent_sensor_{nullptr};
  sensor::Sensor *inverter_temperature_sensor_{nullptr};
  sensor::Sensor *dc_temperature_sensor_{nullptr};
  sensor::Sensor *fault_code_sensor_{nullptr};
  sensor::Sensor *output_source_priority_sensor_{nullptr};
  text_sensor::TextSensor *output_source_priority_text_sensor_{nullptr};
  sensor::Sensor *rated_power_sensor_{nullptr};
  sensor::Sensor *nominal_output_voltage_sensor_{nullptr};
  sensor::Sensor *nominal_output_current_sensor_{nullptr};
  sensor::Sensor *nominal_output_frequency_sensor_{nullptr};
  sensor::Sensor *nominal_apparent_power_sensor_{nullptr};
  sensor::Sensor *nominal_grid_voltage_sensor_{nullptr};
  sensor::Sensor *nominal_grid_current_sensor_{nullptr};
  sensor::Sensor *grid_connected_switch_sensor_{nullptr};
  sensor::Sensor *equalization_interval_sensor_{nullptr};
  sensor::Sensor *equalization_timeout_sensor_{nullptr};
  text_sensor::TextSensor *charger_status_sensor_{nullptr};
  binary_sensor::BinarySensor *binary_on_battery_sensor_{nullptr};
  binary_sensor::BinarySensor *binary_ac_active_sensor_{nullptr};
  binary_sensor::BinarySensor *binary_load_enabled_sensor_{nullptr};
  binary_sensor::BinarySensor *binary_grid_relay_sensor_{nullptr};
  binary_sensor::BinarySensor *binary_charger_source_sensor_{nullptr};
  text_sensor::TextSensor *fault_description_sensor_{nullptr};
  text_sensor::TextSensor *ac_input_range_sensor_{nullptr};
  text_sensor::TextSensor *output_freq_setting_sensor_{nullptr};
  sensor::Sensor *output_voltage_setting_sensor_{nullptr};
};

}  // namespace esphome::rwb1_ble