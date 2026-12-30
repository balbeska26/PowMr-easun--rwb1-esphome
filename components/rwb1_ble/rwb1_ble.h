#pragma once

#include "esphome/components/esp32_ble_client/ble_client_base.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/core/component.h"
#include "esphome/core/gpio.h"

#include <psa/crypto.h>
#include <array>
#include <string>
#include <vector>

namespace esphome::rwb1_ble {

namespace espbt = esphome::esp32_ble_tracker;

struct PollBlock {
  uint16_t start;
  uint16_t count;
  uint32_t interval_ms;  // 0 = use update_interval_
  bool once;             // true = poll once after connect (with retry backoff)
};

inline constexpr size_t POLL_BLOCK_COUNT = 4;
inline constexpr PollBlock POLL_BLOCKS[POLL_BLOCK_COUNT] = {
    {0x1195, 21, 0,      false},   // 4501–4521 PS4Z (fast, every update_interval)
    {0x11A9,  8, 60000,  true},    // 4521–4528 hlg6 (once after connect, 60s retry backoff)
    {0x11B1, 23, 600000, false},   // 4529–4551 settings (10 min)
    {0x11C8, 10, 600000, false},   // 4552–4561 flags + switches (10 min)
};

class RWB1BLE : public esp32_ble_client::BLEClientBase {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  bool parse_device(const espbt::ESPBTDevice &device) override;
  bool gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
                           esp_ble_gattc_cb_param_t *param) override;

  // --- configuration methods ---
  void set_dtu_id(const std::string &dtu_id) { this->dtu_id_ = dtu_id; }
  void set_key_hex(const std::string &key_hex);
  void set_update_interval(uint32_t interval) { this->update_interval_ = interval; }
  void set_activity_led(InternalGPIOPin *pin) { this->activity_led_ = pin; }

  void set_status_sensor(sensor::Sensor *s) { this->status_sensor_ = s; }
  void set_status_text_sensor(text_sensor::TextSensor *s) { this->status_text_sensor_ = s; }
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
  void set_battery_type_sensor(text_sensor::TextSensor *s) { this->battery_type_sensor_ = s; }
  void set_battery_pieces_sensor(sensor::Sensor *s) { this->battery_pieces_sensor_ = s; }
  void set_nominal_battery_voltage_sensor(sensor::Sensor *s) { this->nominal_battery_voltage_sensor_ = s; }
  void set_charger_source_priority_sensor(text_sensor::TextSensor *s) { this->charger_source_priority_sensor_ = s; }
  void set_output_source_priority_sensor(text_sensor::TextSensor *s) { this->output_source_priority_sensor_ = s; }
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
  void set_fault_code_sensor(sensor::Sensor *s) { this->fault_code_sensor_ = s; }
  void set_rated_power_sensor(sensor::Sensor *s) { this->rated_power_sensor_ = s; }
  void set_nominal_output_voltage_sensor(sensor::Sensor *s) { this->nominal_output_voltage_sensor_ = s; }
  void set_nominal_output_current_sensor(sensor::Sensor *s) { this->nominal_output_current_sensor_ = s; }
  void set_nominal_output_frequency_sensor(sensor::Sensor *s) { this->nominal_output_frequency_sensor_ = s; }
  void set_nominal_apparent_power_sensor(sensor::Sensor *s) { this->nominal_apparent_power_sensor_ = s; }
  void set_grid_connected_switch_sensor(sensor::Sensor *s) { this->grid_connected_switch_sensor_ = s; }
  void set_equalization_interval_sensor(sensor::Sensor *s) { this->equalization_interval_sensor_ = s; }
  void set_equalization_timeout_sensor(sensor::Sensor *s) { this->equalization_timeout_sensor_ = s; }
  void set_charger_status_sensor(text_sensor::TextSensor *s) { this->charger_status_sensor_ = s; }

  // NEW (A5): 4517 dual_output_turn_off_voltage, 4518 main_cpu_version, 4520 pv_access_flag
  void set_dual_output_turn_off_voltage_sensor(sensor::Sensor *s) { this->dual_output_turn_off_voltage_sensor_ = s; }
  void set_main_cpu_version_sensor(sensor::Sensor *s) { this->main_cpu_version_sensor_ = s; }
  void set_pv_access_flag_sensor(binary_sensor::BinarySensor *s) { this->pv_access_flag_sensor_ = s; }

  // NEW (B4): 4526 nominal_grid_voltage, 4528 nominal_grid_current, 4538 mains_input_range, 4540 output_set_frequency, 4542 output_set_voltage
  void set_nominal_grid_voltage_sensor(sensor::Sensor *s) { this->nominal_grid_voltage_sensor_ = s; }
  void set_nominal_grid_current_sensor(sensor::Sensor *s) { this->nominal_grid_current_sensor_ = s; }
  void set_mains_input_range_sensor(text_sensor::TextSensor *s) { this->mains_input_range_sensor_ = s; }
  void set_output_set_frequency_sensor(sensor::Sensor *s) { this->output_set_frequency_sensor_ = s; }
  void set_output_set_voltage_sensor(sensor::Sensor *s) { this->output_set_voltage_sensor_ = s; }

  // NEW (B4): 4535 bit mask — 9 flags
  void set_buzzer_function_sensor(binary_sensor::BinarySensor *s) { this->buzzer_function_sensor_ = s; }
  void set_lcd_back_lighting_sensor(binary_sensor::BinarySensor *s) { this->lcd_back_lighting_sensor_ = s; }
  void set_overload_restart_sensor(binary_sensor::BinarySensor *s) { this->overload_restart_sensor_ = s; }
  void set_over_temperature_restart_sensor(binary_sensor::BinarySensor *s) { this->over_temperature_restart_sensor_ = s; }
  void set_beep_primary_source_fail_sensor(binary_sensor::BinarySensor *s) { this->beep_primary_source_fail_sensor_ = s; }
  void set_auto_return_first_page_sensor(binary_sensor::BinarySensor *s) { this->auto_return_first_page_sensor_ = s; }
  void set_overload_to_bypass_sensor(binary_sensor::BinarySensor *s) { this->overload_to_bypass_sensor_ = s; }
  void set_record_fault_code_sensor(binary_sensor::BinarySensor *s) { this->record_fault_code_sensor_ = s; }
  void set_battery_equalization_mode_sensor(binary_sensor::BinarySensor *s) { this->battery_equalization_mode_sensor_ = s; }

  // NEW (C2/C3/C4): 4554 pv_active, 4556 start_balancing, 4553 bits (mppt_charge, mains_conn, pv_working)
  void set_binary_pv_active_sensor(binary_sensor::BinarySensor *s) { this->binary_pv_active_sensor_ = s; }
  void set_start_balancing_sensor(binary_sensor::BinarySensor *s) { this->start_balancing_sensor_ = s; }
  void set_binary_mppt_charge_active_sensor(binary_sensor::BinarySensor *s) { this->binary_mppt_charge_active_sensor_ = s; }
  void set_binary_mains_connected_sensor(binary_sensor::BinarySensor *s) { this->binary_mains_connected_sensor_ = s; }
  void set_binary_pv_working_sensor(binary_sensor::BinarySensor *s) { this->binary_pv_working_sensor_ = s; }

  // NEW (D2): 4561 led_pattern_switch (inverted)
  void set_led_pattern_switch_sensor(sensor::Sensor *s) { this->led_pattern_switch_sensor_ = s; }

  // Existing binary sensors
  void set_binary_on_battery_sensor(binary_sensor::BinarySensor *s) { this->binary_on_battery_sensor_ = s; }
  void set_binary_ac_active_sensor(binary_sensor::BinarySensor *s) { this->binary_ac_active_sensor_ = s; }
  void set_binary_load_enabled_sensor(binary_sensor::BinarySensor *s) { this->binary_load_enabled_sensor_ = s; }

 protected:
  int8_t find_next_due_block_(uint32_t now) const;
  bool prepare_request_();
  void send_next_fragment_();
  void consume_fragment_(const uint8_t *data, size_t length);
  bool decrypt_response_(const std::vector<uint8_t> &message, std::vector<uint8_t> &frame);
  bool publish_modbus_(const std::vector<uint8_t> &frame);
  void blink_activity_();

  static std::string status_code_to_string_(uint16_t code);
  static std::string battery_type_to_string_(uint16_t code);
  static std::string charger_priority_to_string_(uint16_t code);         // P16: CSO/SNU/OSO
  static std::string output_source_priority_to_string_(uint16_t code);   // P01: USB/SUB/SBU/MKS
  static std::string mains_input_range_to_string_(uint16_t code);        // P03: APL/UPS
  static std::string charger_status_to_string_(uint16_t code);
  static uint16_t crc16_modbus_(const uint8_t *data, size_t length);
  static bool hex_to_bytes_(const std::string &hex, std::vector<uint8_t> &out);

  void publish_block_4501_(const uint16_t *w, size_t count);   // 4501–4521 PS4Z
  void publish_block_hlg6_(const uint16_t *w, size_t count);   // 4521–4528 hlg6
  void publish_block_4529_(const uint16_t *w, size_t count);   // 4529–4551 settings
  void publish_block_4552_(const uint16_t *w, size_t count);   // 4552–4561 flags + switches

  std::string dtu_id_;
  std::array<uint8_t, 16> key_{};
  bool key_configured_{false};
  psa_key_id_t aes_key_id_{0};
  
  uint32_t update_interval_{30000};
  uint32_t channel_ready_at_{0};
  uint32_t request_started_{0};
  uint32_t last_connect_attempt_{0};
  uint16_t write_handle_{0};
  uint16_t indicate_handle_{0};
  esp_gatt_write_type_t write_type_{ESP_GATT_WRITE_TYPE_RSP};
  bool notify_registered_{false};
  bool request_pending_{false};
  uint8_t timeout_count_{0};

  uint8_t poll_block_index_{0};
  uint32_t poll_block_last_at_[POLL_BLOCK_COUNT]{};
  bool poll_block_polled_[POLL_BLOCK_COUNT]{};
  char last_cmd_no_[5]{};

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
  sensor::Sensor *battery_pieces_sensor_{nullptr};
  sensor::Sensor *nominal_battery_voltage_sensor_{nullptr};
  text_sensor::TextSensor *charger_source_priority_sensor_{nullptr};
  text_sensor::TextSensor *output_source_priority_sensor_{nullptr};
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
  sensor::Sensor *fault_code_sensor_{nullptr};
  sensor::Sensor *rated_power_sensor_{nullptr};
  sensor::Sensor *nominal_output_voltage_sensor_{nullptr};
  sensor::Sensor *nominal_output_current_sensor_{nullptr};
  sensor::Sensor *nominal_output_frequency_sensor_{nullptr};
  sensor::Sensor *nominal_apparent_power_sensor_{nullptr};
  sensor::Sensor *grid_connected_switch_sensor_{nullptr};
  sensor::Sensor *equalization_interval_sensor_{nullptr};
  sensor::Sensor *equalization_timeout_sensor_{nullptr};
  text_sensor::TextSensor *charger_status_sensor_{nullptr};

  // A5
  sensor::Sensor *dual_output_turn_off_voltage_sensor_{nullptr};
  sensor::Sensor *main_cpu_version_sensor_{nullptr};
  binary_sensor::BinarySensor *pv_access_flag_sensor_{nullptr};

  // B4
  sensor::Sensor *nominal_grid_voltage_sensor_{nullptr};
  sensor::Sensor *nominal_grid_current_sensor_{nullptr};
  text_sensor::TextSensor *mains_input_range_sensor_{nullptr};
  sensor::Sensor *output_set_frequency_sensor_{nullptr};
  sensor::Sensor *output_set_voltage_sensor_{nullptr};
  binary_sensor::BinarySensor *buzzer_function_sensor_{nullptr};
  binary_sensor::BinarySensor *lcd_back_lighting_sensor_{nullptr};
  binary_sensor::BinarySensor *overload_restart_sensor_{nullptr};
  binary_sensor::BinarySensor *over_temperature_restart_sensor_{nullptr};
  binary_sensor::BinarySensor *beep_primary_source_fail_sensor_{nullptr};
  binary_sensor::BinarySensor *auto_return_first_page_sensor_{nullptr};
  binary_sensor::BinarySensor *overload_to_bypass_sensor_{nullptr};
  binary_sensor::BinarySensor *record_fault_code_sensor_{nullptr};
  binary_sensor::BinarySensor *battery_equalization_mode_sensor_{nullptr};

  // C2/C3/C4
  binary_sensor::BinarySensor *binary_pv_active_sensor_{nullptr};
  binary_sensor::BinarySensor *start_balancing_sensor_{nullptr};
  binary_sensor::BinarySensor *binary_mppt_charge_active_sensor_{nullptr};
  binary_sensor::BinarySensor *binary_mains_connected_sensor_{nullptr};
  binary_sensor::BinarySensor *binary_pv_working_sensor_{nullptr};

  // D2
  sensor::Sensor *led_pattern_switch_sensor_{nullptr};

  // existing binary sensors
  binary_sensor::BinarySensor *binary_on_battery_sensor_{nullptr};
  binary_sensor::BinarySensor *binary_ac_active_sensor_{nullptr};
  binary_sensor::BinarySensor *binary_load_enabled_sensor_{nullptr};
};

}  // namespace esphome::rwb1_ble
