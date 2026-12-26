#include "rwb1_ble.h"

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <cstdio>
#include <cmath>
#include <cstring>

#include <esp_gattc_api.h>
#include <esp_gatt_defs.h>
#include <esp_random.h>
#include <psa/crypto.h>
#include <mbedtls/base64.h>

namespace esphome::rwb1_ble {

static const char *const TAG = "rwb1_ble";
static constexpr uint16_t SERVICE_UUID = 0xFEE7;
static constexpr uint16_t WRITE_UUID = 0xFED5;
static constexpr uint16_t NOTIFY_UUID = 0xFED6;

static constexpr uint32_t REQUEST_TIMEOUT_MIN_MS = 10000;
static constexpr uint32_t CONNECT_BACKOFF_MS = 5000;
static constexpr uint8_t MAX_RX_FRAGMENTS = 32;
static constexpr uint32_t FIRST_POLL_DELAY_MS = 500;
static constexpr uint32_t TX_NR_PACING_MS = 20;
static constexpr uint8_t MAX_BLOCK_ATTEMPTS = 3;

struct PollBlock {
  uint16_t start;
  uint16_t count;
  bool once_per_connection;
};

static constexpr PollBlock POLL_BLOCKS[POLL_BLOCK_COUNT] = {
    {0x1195, 21, false},  // 0: 4501-4521 operational
    {0x11AA, 30, true},   // 1: 4522-4551 passport/config (once per connection)
    {0x11C8,  6, false},  // 2: 4552-4557 status/flags/temperature
    {0x11B1,  2, false},  // 3: 4529-4530 fault code + grid relay
    {0x11D3,  2, false},  // 4: 4563-4564 PV2 (optional, enable_pv2)
};
static_assert(sizeof(POLL_BLOCKS) / sizeof(POLL_BLOCKS[0]) == POLL_BLOCK_COUNT,
              "POLL_BLOCK_COUNT must match POLL_BLOCKS array size");

static constexpr uint8_t DEBUG_BLOCK_COUNT = 6;
static constexpr PollBlock DEBUG_BLOCKS[DEBUG_BLOCK_COUNT] = {
    {0x1195, 14, false},  // 4501-4514
    {0x11A3, 14, false},  // 4515-4528
    {0x11B1, 14, false},  // 4529-4542
    {0x11BF, 14, false},  // 4543-4556
    {0x11CD, 14, false},  // 4557-4570
    {0x11DB, 14, false},  // 4571-4584
};

static constexpr uint8_t BLOCK_IDX_FAULT_GRID = 3;
static constexpr uint8_t BLOCK_IDX_PV2 = 4;

void RWB1BLE::setup() {
  BLEClientBase::setup();
  if (this->activity_led_ != nullptr) {
    this->activity_led_->setup();
    this->activity_led_->digital_write(false);
  }

  // --- PSA crypto init (must be before any key import) ---
  psa_status_t status = psa_crypto_init();
  if (status != PSA_SUCCESS) {
    ESP_LOGE(TAG, "PSA crypto init failed: %d", static_cast<int>(status));
    this->mark_failed();
    return;
  }

  if (!this->key_configured_) {
    if (this->key_hex_requested_) {
      ESP_LOGE(TAG, "Explicit RWB1_AES_KEY_HEX was rejected; fix it or remove it and use dtu_id");
      this->mark_failed();
      return;
    }
    if (this->dtu_id_.empty()) {
      ESP_LOGE(TAG, "dtu_id is required when no explicit key is configured");
      this->mark_failed();
      return;
    }
    // Derive AES key = MD5(dtu_id + "SEC_") using PSA Crypto API.
    const std::string key_input = this->dtu_id_ + "SEC_";
    size_t hash_len = 0;
    psa_status_t hash_status = psa_hash_compute(
        PSA_ALG_MD5,
        reinterpret_cast<const uint8_t *>(key_input.data()),
        key_input.size(),
        this->key_.data(),
        this->key_.size(),
        &hash_len);
    if (hash_status != PSA_SUCCESS || hash_len != this->key_.size()) {
      ESP_LOGE(TAG, "Could not derive the local key (PSA hash: %d)", static_cast<int>(hash_status));
      this->mark_failed();
      return;
    }
  }

  // --- Import the AES key into PSA once. ---
  psa_key_attributes_t key_attr = psa_key_attributes_init();
  psa_set_key_type(&key_attr, PSA_KEY_TYPE_AES);
  psa_set_key_usage_flags(&key_attr, PSA_KEY_USAGE_ENCRYPT | PSA_KEY_USAGE_DECRYPT);
  psa_set_key_algorithm(&key_attr, PSA_ALG_CBC_NO_PADDING);
  psa_status_t import_status = psa_import_key(&key_attr, this->key_.data(),
                                              this->key_.size(), &this->key_id_);
  if (import_status != PSA_SUCCESS) {
    ESP_LOGE(TAG, "PSA import_key failed: %d", static_cast<int>(import_status));
    this->mark_failed();
    return;
  }

  ESP_LOGI(TAG, "Read-only RWB1 BLE telemetry component started (PV2 %s, debug_dump %s)",
           this->pv2_enabled_ ? "enabled" : "disabled",
           this->debug_dump_ ? "ON" : "off");
}

void RWB1BLE::set_key_hex(const std::string &key_hex) {
  this->key_hex_requested_ = true;
  std::vector<uint8_t> key;
  if (!this->hex_to_bytes_(key_hex, key)) {
    ESP_LOGE(TAG, "RWB1_AES_KEY_HEX is not valid hex (got %u chars)", static_cast<unsigned>(key_hex.size()));
    return;
  }
  if (key.size() != this->key_.size()) {
    ESP_LOGE(TAG, "RWB1_AES_KEY_HEX must be %u hex chars (16 bytes), got %u",
             static_cast<unsigned>(this->key_.size() * 2), static_cast<unsigned>(key_hex.size()));
    return;
  }
  std::copy(key.begin(), key.end(), this->key_.begin());
  this->key_configured_ = true;
}

void RWB1BLE::dump_config() {
  ESP_LOGCONFIG(TAG, "EASUN RWB1 BLE (read-only):");
  ESP_LOGCONFIG(TAG, "  Update interval: %lu ms", static_cast<unsigned long>(this->update_interval_));
  ESP_LOGCONFIG(TAG, "  Discovery: automatic by SSL_ prefix (backoff %lu ms)", static_cast<unsigned long>(CONNECT_BACKOFF_MS));
  ESP_LOGCONFIG(TAG, "  Key source: %s", this->key_hex_requested_ ? "explicit RWB1_AES_KEY_HEX" : "derived from dtu_id");
  ESP_LOGCONFIG(TAG, "  Configuration writes: disabled");
  ESP_LOGCONFIG(TAG, "  PV2 polling (4563-4564): %s", this->pv2_enabled_ ? "enabled" : "disabled");
  ESP_LOGCONFIG(TAG, "  Debug dump (4501-4584 raw): %s", this->debug_dump_ ? "ON" : "off");
}

bool RWB1BLE::parse_device(const espbt::ESPBTDevice &device) {
  if (this->state() != espbt::ClientState::IDLE)
    return false;
  const uint32_t now = millis();
  if (this->last_connect_attempt_ != 0 && now - this->last_connect_attempt_ < CONNECT_BACKOFF_MS)
    return false;
  const auto &name = device.get_name();
  if (name.size() < 4 || memcmp(name.c_str(), "SSL_", 4) != 0)
    return false;
  this->set_address(device.address_uint64());
  this->set_remote_addr_type(device.get_address_type());
  this->set_state(espbt::ClientState::DISCOVERED);
  this->last_connect_attempt_ = now;
  ESP_LOGI(TAG, "RWB1 discovered; starting connection");
  return true;
}

void RWB1BLE::loop() {
  BLEClientBase::loop();
  if (this->is_failed())
    return;
  const uint32_t now = millis();

  const uint32_t request_timeout = std::max<uint32_t>(REQUEST_TIMEOUT_MIN_MS, this->update_interval_ * 2);
  if (this->request_pending_ && now - this->request_started_ > request_timeout) {
    ESP_LOGW(TAG, "RWB1 telemetry request timed out (%u/3)", this->timeout_count_ + 1);
    this->request_pending_ = false;
    this->tx_fragments_.clear();
    this->tx_index_ = 0;
    this->last_tx_ms_ = 0;
    this->rx_fragments_.clear();
    this->rx_total_ = 0;
    this->status_set_warning();
    this->fail_current_poll_();
    if (++this->timeout_count_ >= 3) {
      ESP_LOGW(TAG, "Too many BLE timeouts, forcing reconnect");
      this->timeout_count_ = 0;
      this->last_connect_attempt_ = millis();
      this->disconnect();
    }
  }

  if (this->state() == espbt::ClientState::ESTABLISHED && this->notify_registered_ && !this->request_pending_ &&
      (this->last_poll_ == 0 || now - this->last_poll_ >= this->update_interval_)) {
    if (this->last_poll_ == 0 && now - this->channel_ready_at_ < FIRST_POLL_DELAY_MS)
      return;
    if (this->prepare_request_()) {
      this->last_poll_ = now;
      this->send_next_fragment_();
    }
  }

  if (this->request_pending_ && this->write_type_ == ESP_GATT_WRITE_TYPE_NO_RSP &&
      this->tx_index_ > 0 && this->tx_index_ < this->tx_fragments_.size() &&
      millis() - this->last_tx_ms_ >= TX_NR_PACING_MS) {
    this->last_tx_ms_ = millis();
    this->send_next_fragment_();
  }
}

bool RWB1BLE::gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
                                  esp_ble_gattc_cb_param_t *param) {
  if (!BLEClientBase::gattc_event_handler(event, gattc_if, param))
    return false;

  switch (event) {
    case ESP_GATTC_OPEN_EVT:
      if (param->open.status == ESP_GATT_OK) {
        ESP_LOGI(TAG, "BLE connection open (conn_id=%u)", param->open.conn_id);
      } else {
        ESP_LOGW(TAG, "BLE connection failed, status=%d", param->open.status);
        this->last_connect_attempt_ = millis();
      }
      break;
    case ESP_GATTC_CFG_MTU_EVT:
      ESP_LOGI(TAG, "MTU negotiated: %u", param->cfg_mtu.mtu);
      break;
    case ESP_GATTC_SEARCH_CMPL_EVT: {
      auto *write = this->get_characteristic(espbt::ESPBTUUID::from_uint16(SERVICE_UUID), espbt::ESPBTUUID::from_uint16(WRITE_UUID));
      auto *notify = this->get_characteristic(espbt::ESPBTUUID::from_uint16(SERVICE_UUID), espbt::ESPBTUUID::from_uint16(NOTIFY_UUID));
      if (write == nullptr || notify == nullptr) {
        ESP_LOGE(TAG, "FED5/FED6 characteristics not found");
        this->status_set_error();
        this->disconnect();
        break;
      }
      this->write_handle_ = write->handle;
      this->notify_handle_ = notify->handle;
      this->status_clear_error();
      ESP_LOGI(TAG, "FED5 handle=0x%04X props=0x%02X, FED6 handle=0x%04X props=0x%02X",
               write->handle, write->properties, notify->handle, notify->properties);
      if ((write->properties & ESP_GATT_CHAR_PROP_BIT_WRITE) == 0 &&
          (write->properties & ESP_GATT_CHAR_PROP_BIT_WRITE_NR) != 0) {
        this->write_type_ = ESP_GATT_WRITE_TYPE_NO_RSP;
        ESP_LOGI(TAG, "FED5 only supports WRITE_NR; using no-response writes");
      } else {
        this->write_type_ = ESP_GATT_WRITE_TYPE_RSP;
        ESP_LOGI(TAG, "FED5 supports WRITE_RSP; using acknowledged writes");
      }
      if (esp_ble_gattc_register_for_notify(gattc_if, this->get_remote_bda(), this->notify_handle_) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to register for notifications");
        this->status_set_error();
        this->disconnect();
      }
      break;
    }
    case ESP_GATTC_REG_FOR_NOTIFY_EVT:
      if (param->reg_for_notify.handle == this->notify_handle_) {
        this->notify_registered_ = param->reg_for_notify.status == ESP_GATT_OK;
        if (this->notify_registered_) {
          ESP_LOGI(TAG, "RWB1 telemetry channel ready (first poll in %u ms)", static_cast<unsigned>(FIRST_POLL_DELAY_MS));
          this->channel_ready_at_ = millis();
          this->last_poll_ = 0;
        } else {
          ESP_LOGE(TAG, "Failed to register for notifications, status=%d", param->reg_for_notify.status);
          this->status_set_error();
          this->disconnect();
        }
      }
      break;
    case ESP_GATTC_WRITE_CHAR_EVT:
      if (param->write.handle == this->write_handle_ && this->request_pending_) {
        if (param->write.status != ESP_GATT_OK) {
          ESP_LOGW(TAG, "Write fragment failed, status=%d", param->write.status);
          this->request_pending_ = false;
          this->tx_fragments_.clear();
          this->tx_index_ = 0;
          this->last_tx_ms_ = 0;
          this->rx_fragments_.clear();
          this->rx_total_ = 0;
          this->status_set_warning();
          this->fail_current_poll_();
          if (++this->timeout_count_ >= 3) {
            ESP_LOGW(TAG, "Too many write failures, forcing reconnect");
            this->timeout_count_ = 0;
            this->last_connect_attempt_ = millis();
            this->disconnect();
          }
        } else {
          this->send_next_fragment_();
        }
      }
      break;
    case ESP_GATTC_NOTIFY_EVT:
      if (param->notify.handle == this->notify_handle_) {
        this->consume_fragment_(param->notify.value, param->notify.value_len);
      } else {
        ESP_LOGW(TAG, "Ignoring NOTIFY_EVT on unexpected handle 0x%04X", param->notify.handle);
      }
      break;
    case ESP_GATTC_DISCONNECT_EVT:
    case ESP_GATTC_CLOSE_EVT:
      this->notify_registered_ = false;
      this->request_pending_ = false;
      this->timeout_count_ = 0;
      this->write_handle_ = 0;
      this->notify_handle_ = 0;
      this->tx_fragments_.clear();
      this->tx_index_ = 0;
      this->last_tx_ms_ = 0;
      this->rx_fragments_.clear();
      this->rx_total_ = 0;
      this->poll_block_index_ = 0;
      this->current_block_idx_ = 0;
      this->debug_block_index_ = 0;
      this->current_block_start_ = 0;
      this->block_done_.fill(false);
      this->block_attempts_.fill(0);
      this->current_cmd_no_.fill('\0');
      this->cmd_no_echo_warned_ = false;
      break;
    default:
      break;
  }
  return true;
}

bool RWB1BLE::prepare_request_() {
  if (this->write_handle_ == 0)
    return false;

  size_t idx;
  const PollBlock *blk_ptr;

  if (this->debug_dump_) {
    idx = this->debug_block_index_;
    this->debug_block_index_ = static_cast<uint8_t>((this->debug_block_index_ + 1) % DEBUG_BLOCK_COUNT);
    blk_ptr = &DEBUG_BLOCKS[idx];
  } else {
    idx = POLL_BLOCK_COUNT;
    for (size_t i = 0; i < POLL_BLOCK_COUNT; i++) {
      if (POLL_BLOCKS[i].once_per_connection && !this->block_done_[i]) {
        idx = i;
        break;
      }
    }
    if (idx == POLL_BLOCK_COUNT) {
      for (size_t k = 0; k < POLL_BLOCK_COUNT; k++) {
        size_t j = (this->poll_block_index_ + k) % POLL_BLOCK_COUNT;
        if (POLL_BLOCKS[j].once_per_connection)
          continue;
        if (this->block_done_[j])
          continue;
        if (j == BLOCK_IDX_PV2 && !this->pv2_enabled_)
          continue;
        idx = j;
        break;
      }
    }
    if (idx == POLL_BLOCK_COUNT) {
      ESP_LOGW(TAG, "No pollable block left; forcing reconnect to reset skipped blocks");
      this->last_connect_attempt_ = millis();
      this->disconnect();
      return false;
    }
    if (POLL_BLOCKS[idx].once_per_connection && ++this->block_attempts_[idx] > MAX_BLOCK_ATTEMPTS) {
      ESP_LOGW(TAG, "Block 0x%04X: %u attempts failed; skipping until reconnect",
               POLL_BLOCKS[idx].start, static_cast<unsigned>(MAX_BLOCK_ATTEMPTS));
      this->block_done_[idx] = true;
      for (size_t k = 0; k < POLL_BLOCK_COUNT; k++) {
        size_t j = (this->poll_block_index_ + k) % POLL_BLOCK_COUNT;
        if (POLL_BLOCKS[j].once_per_connection)
          continue;
        if (this->block_done_[j])
          continue;
        if (j == BLOCK_IDX_PV2 && !this->pv2_enabled_)
          continue;
        idx = j;
        break;
      }
    }
    blk_ptr = &POLL_BLOCKS[idx];
  }

  const PollBlock &blk = *blk_ptr;

  static constexpr char ALPHANUM[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
  static constexpr uint32_t CHARSET = sizeof(ALPHANUM) - 1;
  std::array<char, 5> cmd_no{};
  const uint32_t reject_limit = UINT32_MAX - (UINT32_MAX % CHARSET);
  for (size_t i = 0; i < 4; i++) {
    uint32_t r;
    do { r = esp_random(); } while (r >= reject_limit);
    cmd_no[i] = ALPHANUM[r % CHARSET];
  }
  cmd_no[4] = '\0';

  uint8_t raw_req[6];
  raw_req[0] = 0x05;
  raw_req[1] = 0x03;
  raw_req[2] = static_cast<uint8_t>((blk.start >> 8) & 0xFF);
  raw_req[3] = static_cast<uint8_t>(blk.start & 0xFF);
  raw_req[4] = static_cast<uint8_t>((blk.count >> 8) & 0xFF);
  raw_req[5] = static_cast<uint8_t>(blk.count & 0xFF);

  const uint16_t crc = this->crc16_modbus_(raw_req, 6);
  char req_hex[17];
  snprintf(req_hex, sizeof(req_hex), "%02X%02X%02X%02X%02X%02X%02X%02X",
           raw_req[0], raw_req[1], raw_req[2], raw_req[3], raw_req[4], raw_req[5],
           static_cast<uint8_t>(crc & 0xFF), static_cast<uint8_t>((crc >> 8) & 0xFF));

  char json[512];
  const int json_length = snprintf(
      json, sizeof(json),
      "{\"CID\":30024,\"PL\":{\"Req\":\"%s\",\"Uart\":{\"BaudRate\":2400,\"DataBit\":8,"
      "\"ParityBit\":\"NONE\",\"StopBit\":1},\"CmdType\":\"gatherSingleDevProps\",\"CmdNo\":\"%s\"}}",
      req_hex, cmd_no.data());
  if (json_length <= 0 || static_cast<size_t>(json_length) >= sizeof(json))
    return false;

  const size_t padded_length = ((static_cast<size_t>(json_length) + 15) / 16) * 16;
  std::vector<uint8_t> padded(padded_length, 0);
  memcpy(padded.data(), json, json_length);

  // --- Multi-part AES-CBC encryption with IV = key (no padding). ---
  std::vector<uint8_t> encrypted(padded_length);
  psa_cipher_operation_t cipher_op = psa_cipher_operation_init();
  psa_status_t status = psa_cipher_encrypt_setup(&cipher_op, this->key_id_, PSA_ALG_CBC_NO_PADDING);
  if (status == PSA_SUCCESS)
    status = psa_cipher_set_iv(&cipher_op, this->key_.data(), this->key_.size());
  size_t out_len = 0;
  size_t total_out = 0;
  if (status == PSA_SUCCESS) {
    status = psa_cipher_update(&cipher_op, padded.data(), padded.size(),
                               encrypted.data(), encrypted.size(), &out_len);
    total_out = out_len;
  }
  if (status == PSA_SUCCESS) {
    status = psa_cipher_finish(&cipher_op, encrypted.data() + total_out,
                               encrypted.size() - total_out, &out_len);
    total_out += out_len;
  }
  psa_cipher_abort(&cipher_op);
  if (status != PSA_SUCCESS) {
    ESP_LOGE(TAG, "PSA encrypt failed: %d", static_cast<int>(status));
    return false;
  }
  encrypted.resize(total_out);

  size_t encoded_length = 0;
  std::vector<uint8_t> encoded(((encrypted.size() + 2) / 3) * 4 + 1);
  int b64_result = mbedtls_base64_encode(encoded.data(), encoded.size(), &encoded_length, encrypted.data(), encrypted.size());
  if (b64_result != 0)
    return false;
  encoded.resize(encoded_length);

  const uint16_t mtu = this->mtu_;
  const size_t fragment_payload = std::max<size_t>(1, std::min<size_t>(227, mtu > 6 ? mtu - 6 : 17));
  const size_t total = (encoded.size() + fragment_payload - 1) / fragment_payload;
  if (total == 0 || total > 255)
    return false;
  this->tx_fragments_.clear();
  for (size_t offset = 0, index = 1; offset < encoded.size(); offset += fragment_payload, index++) {
    const size_t length = std::min(fragment_payload, encoded.size() - offset);
    std::vector<uint8_t> fragment;
    fragment.reserve(length + 3);
    fragment.push_back(static_cast<uint8_t>(index));
    fragment.push_back(static_cast<uint8_t>(total));
    fragment.push_back(static_cast<uint8_t>(length));
    fragment.insert(fragment.end(), encoded.begin() + offset, encoded.begin() + offset + length);
    this->tx_fragments_.push_back(std::move(fragment));
  }
  this->tx_index_ = 0;
  this->current_cmd_no_ = cmd_no;
  this->current_block_idx_ = static_cast<uint8_t>(idx);
  this->current_block_start_ = blk.start;
  this->request_pending_ = true;
  this->request_started_ = millis();
  return true;
}

void RWB1BLE::send_next_fragment_() {
  if (!this->request_pending_ || this->tx_index_ >= this->tx_fragments_.size())
    return;
  auto &fragment = this->tx_fragments_[this->tx_index_];
  const auto status = esp_ble_gattc_write_char(this->get_gattc_if(), this->get_conn_id(), this->write_handle_,
                                               fragment.size(), fragment.data(), this->write_type_,
                                               ESP_GATT_AUTH_REQ_NONE);
  if (status != ESP_OK) {
    ESP_LOGW(TAG, "Could not send fragment %u/%u, status=%d",
             static_cast<unsigned>(this->tx_index_ + 1), static_cast<unsigned>(this->tx_fragments_.size()), status);
    this->request_pending_ = false;
    this->tx_fragments_.clear();
    this->tx_index_ = 0;
    this->last_tx_ms_ = 0;
    this->rx_fragments_.clear();
    this->rx_total_ = 0;
    this->status_set_warning();
    this->fail_current_poll_();
    if (++this->timeout_count_ >= 3) {
      ESP_LOGW(TAG, "Too many write failures, forcing reconnect");
      this->timeout_count_ = 0;
      this->last_connect_attempt_ = millis();
      this->disconnect();
    }
  } else {
    this->tx_index_++;
    this->last_tx_ms_ = millis();
    this->blink_activity_();
  }
}

void RWB1BLE::fail_current_poll_() {
  if (this->current_block_idx_ >= POLL_BLOCK_COUNT)
    return;
  const size_t i = this->current_block_idx_;
  if (POLL_BLOCKS[i].once_per_connection)
    return;
  if (++this->block_attempts_[i] > MAX_BLOCK_ATTEMPTS) {
    ESP_LOGW(TAG, "Block 0x%04X: %u consecutive failures; skipping until reconnect",
             POLL_BLOCKS[i].start, static_cast<unsigned>(MAX_BLOCK_ATTEMPTS));
    this->block_done_[i] = true;
  }
  this->poll_block_index_ = static_cast<uint8_t>((i + 1) % POLL_BLOCK_COUNT);
}

void RWB1BLE::consume_fragment_(const uint8_t *data, size_t length) {
  if (!this->request_pending_ || length < 3)
    return;
  const uint8_t index = data[0];
  const uint8_t total = data[1];
  const uint8_t payload_length = data[2];
  if (index == 0 || total == 0 || total > MAX_RX_FRAGMENTS || index > total || payload_length != length - 3) {
    ESP_LOGW(TAG, "Malformed fragment (index=%u, total=%u, payload=%u, len=%u), dropped",
             static_cast<unsigned>(index), static_cast<unsigned>(total),
             static_cast<unsigned>(payload_length), static_cast<unsigned>(length));
    return;
  }
  if (total != this->rx_total_ || this->rx_fragments_.empty()) {
    this->rx_total_ = total;
    this->rx_fragments_.assign(total, {});
  }
  if (this->rx_fragments_.size() != total)
    return;
  this->rx_fragments_[index - 1].assign(data + 3, data + length);
  for (const auto &fragment : this->rx_fragments_)
    if (fragment.empty())
      return;

  std::vector<uint8_t> message;
  for (const auto &fragment : this->rx_fragments_)
    message.insert(message.end(), fragment.begin(), fragment.end());
  this->rx_fragments_.clear();
  this->rx_total_ = 0;

  std::vector<uint8_t> frame;
  const auto result = this->decrypt_response_(message, frame);
  if (result == DecryptResult::STALE_CMD_NO) {
    ESP_LOGD(TAG, "Ignoring stale response");
    return;
  }
  if (result == DecryptResult::OK) {
    this->timeout_count_ = 0;
    if (this->publish_modbus_(frame)) {
      this->status_clear_warning();
      if (!this->debug_dump_ && this->current_block_idx_ < POLL_BLOCK_COUNT) {
        const size_t i = this->current_block_idx_;
        if (POLL_BLOCKS[i].once_per_connection) {
          this->block_done_[i] = true;
          ESP_LOGI(TAG, "Block 0x%04X (passport/config) received; will not re-poll until reconnect", POLL_BLOCKS[i].start);
        } else {
          this->block_attempts_[i] = 0;
        }
        this->poll_block_index_ = static_cast<uint8_t>((i + 1) % POLL_BLOCK_COUNT);
      }
      this->blink_activity_();
    } else {
      ESP_LOGW(TAG, "Invalid Modbus frame");
      this->status_set_warning();
    }
  } else {
    ESP_LOGW(TAG, "Invalid RWB1 response");
    this->status_set_warning();
  }
  this->request_pending_ = false;
  this->tx_fragments_.clear();
  this->tx_index_ = 0;
  this->last_tx_ms_ = 0;
}

RWB1BLE::DecryptResult RWB1BLE::decrypt_response_(const std::vector<uint8_t> &message, std::vector<uint8_t> &frame) {
  size_t decoded_length = 0;
  std::vector<uint8_t> encrypted((message.size() * 3) / 4 + 4);
  if (mbedtls_base64_decode(encrypted.data(), encrypted.size(), &decoded_length, message.data(), message.size()) != 0 ||
      decoded_length == 0 || decoded_length % 16 != 0)
    return DecryptResult::FAILED;
  encrypted.resize(decoded_length);

  // --- Multi-part AES-CBC decryption with IV = key (no padding). ---
  std::vector<uint8_t> plaintext(encrypted.size());
  psa_cipher_operation_t cipher_op = psa_cipher_operation_init();
  psa_status_t status = psa_cipher_decrypt_setup(&cipher_op, this->key_id_, PSA_ALG_CBC_NO_PADDING);
  if (status == PSA_SUCCESS)
    status = psa_cipher_set_iv(&cipher_op, this->key_.data(), this->key_.size());
  size_t out_len = 0;
  size_t total_out = 0;
  if (status == PSA_SUCCESS) {
    status = psa_cipher_update(&cipher_op, encrypted.data(), encrypted.size(),
                               plaintext.data(), plaintext.size(), &out_len);
    total_out = out_len;
  }
  if (status == PSA_SUCCESS) {
    status = psa_cipher_finish(&cipher_op, plaintext.data() + total_out,
                               plaintext.size() - total_out, &out_len);
    total_out += out_len;
  }
  psa_cipher_abort(&cipher_op);
  if (status != PSA_SUCCESS)
    return DecryptResult::FAILED;
  plaintext.resize(total_out);

  while (!plaintext.empty() && plaintext.back() == 0)
    plaintext.pop_back();
  const std::string json(plaintext.begin(), plaintext.end());
  if (json.find("\"CID\":30025") == std::string::npos || json.find("\"RC\":0") == std::string::npos) {
    ESP_LOGW(TAG, "RWB1 rejected command: %.160s", json.c_str());
    return DecryptResult::FAILED;
  }

  if (this->current_cmd_no_[0] != '\0') {
    static constexpr char CN_MARKER[] = "\"CmdNo\":\"";
    const size_t cn_start = json.find(CN_MARKER);
    if (cn_start != std::string::npos) {
      const size_t cn_val = cn_start + sizeof(CN_MARKER) - 1;
      const size_t cn_end = json.find('"', cn_val);
      if (cn_end != std::string::npos) {
        const size_t cn_len = cn_end - cn_val;
        if (cn_len == 0) {
          if (!this->cmd_no_echo_warned_) {
            ESP_LOGW(TAG, "Response has empty CmdNo; publishing unverified");
            this->cmd_no_echo_warned_ = true;
          }
        } else if (cn_len != 4 || memcmp(json.data() + cn_val, this->current_cmd_no_.data(), 4) != 0) {
          return DecryptResult::STALE_CMD_NO;
        }
      }
    }
  }

  static constexpr char RSP_MARKER[] = "\"Rsp\":\"";
  const size_t start = json.find(RSP_MARKER);
  if (start == std::string::npos)
    return DecryptResult::FAILED;
  const size_t value_start = start + sizeof(RSP_MARKER) - 1;
  const size_t end = json.find('"', value_start);
  if (end == std::string::npos)
    return DecryptResult::FAILED;
  return this->hex_to_bytes_(json.substr(value_start, end - value_start), frame) ? DecryptResult::OK : DecryptResult::FAILED;
}

bool RWB1BLE::publish_modbus_(const std::vector<uint8_t> &frame) {
  if (frame.size() < 5 || frame[0] != 0x05 || frame[1] != 0x03)
    return false;
  const uint8_t byte_count = frame[2];
  if (frame.size() != static_cast<size_t>(byte_count) + 5)
    return false;
  const uint16_t expected_crc = frame[frame.size() - 2] | (static_cast<uint16_t>(frame[frame.size() - 1]) << 8);
  if (this->crc16_modbus_(frame.data(), frame.size() - 2) != expected_crc)
    return false;

  const size_t reg_count = byte_count / 2;
  std::vector<uint16_t> words(reg_count);
  for (size_t i = 0; i < reg_count; i++)
    words[i] = frame[3 + i * 2] | (static_cast<uint16_t>(frame[4 + i * 2]) << 8);

  if (this->debug_dump_) {
    for (size_t i = 0; i < reg_count; i++) {
      const uint16_t addr = this->current_block_start_ + i;
      ESP_LOGI(TAG, "DUMP[%u] = 0x%04X = %u  (dec/10 = %u.%u)",
               addr, words[i], words[i], words[i] / 10, words[i] % 10);
    }
    return true;
  }

  switch (reg_count) {
    case 21:
      this->publish_block_4501_(words.data(), reg_count);
      return true;
    case 30:
      this->publish_block_4522_(words.data(), reg_count);
      return true;
    case 6:
      this->publish_block_4552_(words.data(), reg_count);
      return true;
    case 2:
      if (this->current_block_idx_ == BLOCK_IDX_FAULT_GRID) {
        this->publish_block_4529_(words.data(), reg_count);
        return true;
      }
      if (this->current_block_idx_ == BLOCK_IDX_PV2) {
        this->publish_block_4563_(words.data(), reg_count);
        return true;
      }
      ESP_LOGW(TAG, "Unexpected count=2 response for block#%u", static_cast<unsigned>(this->current_block_idx_));
      return false;
    default:
      ESP_LOGW(TAG, "Unexpected register count: %u", static_cast<unsigned>(reg_count));
      return false;
  }
}

void RWB1BLE::publish_block_4501_(const uint16_t *words, size_t count) {
  if (count < 21)
    return;
  const float pv1_v = (words[3] * 0.1f) < 5.0f ? 0.0f : (words[3] * 0.1f);

  if (this->status_sensor_) this->status_sensor_->publish_state(words[0]);
  if (this->status_text_sensor_) this->status_text_sensor_->publish_state(this->status_code_to_string_(words[0]));
  if (this->grid_voltage_sensor_) this->grid_voltage_sensor_->publish_state(words[1] * 0.1f);
  if (this->grid_frequency_sensor_) this->grid_frequency_sensor_->publish_state(words[2] * 0.1f);
  if (this->pv_voltage_sensor_) this->pv_voltage_sensor_->publish_state(pv1_v);
  if (this->pv_current_sensor_) {
    const float pv_i = (pv1_v > 10.0f && words[4] > 0) ? (static_cast<float>(words[4]) / pv1_v) : 0.0f;
    this->pv_current_sensor_->publish_state(pv_i);
  }
  if (this->pv_power_sensor_) this->pv_power_sensor_->publish_state(words[4]);
  if (this->pv_total_power_sensor_ && !this->pv2_enabled_)
    this->pv_total_power_sensor_->publish_state(static_cast<uint32_t>(words[4]));
  if (this->battery_voltage_sensor_) this->battery_voltage_sensor_->publish_state(words[5] * 0.1f);
  if (this->battery_soc_sensor_) {
    float soc = static_cast<float>(words[6]);
    if (soc > 100.0f) soc = 100.0f;
    this->battery_soc_sensor_->publish_state(soc);
  }
  if (this->battery_charge_current_sensor_) this->battery_charge_current_sensor_->publish_state(words[7]);
  if (this->battery_discharge_current_sensor_) this->battery_discharge_current_sensor_->publish_state(words[8]);
  if (this->output_voltage_sensor_) this->output_voltage_sensor_->publish_state(words[9] * 0.1f);
  if (this->output_frequency_sensor_) this->output_frequency_sensor_->publish_state(words[10] * 0.1f);
  if (this->load_apparent_power_sensor_) this->load_apparent_power_sensor_->publish_state(words[11]);
  if (this->load_active_power_sensor_) this->load_active_power_sensor_->publish_state(words[12]);
  if (this->load_percent_sensor_) {
    float lp = static_cast<float>(words[13]);
    if (lp > 100.0f) lp = 100.0f;
    this->load_percent_sensor_->publish_state(lp);
  }
  if (this->dc_temperature_sensor_) this->dc_temperature_sensor_->publish_state(words[16] * 0.1f);
  if (this->rated_power_sensor_) this->rated_power_sensor_->publish_state(words[20]);
}

void RWB1BLE::publish_block_4522_(const uint16_t *w, size_t count) {
  if (count < 30)
    return;

  if (this->nominal_apparent_power_sensor_) this->nominal_apparent_power_sensor_->publish_state(w[0]);
  if (this->nominal_output_voltage_sensor_) this->nominal_output_voltage_sensor_->publish_state(w[1]);
  if (this->nominal_output_current_sensor_) this->nominal_output_current_sensor_->publish_state(w[2]);
  if (this->nominal_battery_voltage_sensor_) this->nominal_battery_voltage_sensor_->publish_state(w[3] * 0.1f);
  if (this->nominal_grid_voltage_sensor_) this->nominal_grid_voltage_sensor_->publish_state(w[4]);
  if (this->nominal_output_frequency_sensor_) this->nominal_output_frequency_sensor_->publish_state(w[5] * 0.1f);
  if (this->nominal_grid_current_sensor_) this->nominal_grid_current_sensor_->publish_state(w[6]);
  if (this->charger_source_priority_sensor_)
    this->charger_source_priority_sensor_->publish_state(this->charger_priority_to_string_(w[14]));
  if (this->output_source_priority_sensor_) this->output_source_priority_sensor_->publish_state(w[15]);
  if (this->output_source_priority_text_sensor_)
    this->output_source_priority_text_sensor_->publish_state(this->output_source_priority_to_string_(w[15]));
  if (this->ac_input_range_sensor_)
    this->ac_input_range_sensor_->publish_state(this->ac_input_range_to_string_(w[16]));
  if (this->battery_type_sensor_)
    this->battery_type_sensor_->publish_state(this->battery_type_to_string_(w[17]));
  if (this->output_freq_setting_sensor_)
    this->output_freq_setting_sensor_->publish_state(this->output_freq_setting_to_string_(w[18]));
  if (this->max_charge_current_sensor_) this->max_charge_current_sensor_->publish_state(w[19]);
  if (this->output_voltage_setting_sensor_) this->output_voltage_setting_sensor_->publish_state(w[20]);
  if (this->max_ac_charge_current_sensor_) this->max_ac_charge_current_sensor_->publish_state(w[21]);
  if (this->back_to_grid_voltage_sensor_) this->back_to_grid_voltage_sensor_->publish_state(w[22] * 0.1f);
  if (this->back_to_battery_voltage_sensor_) this->back_to_battery_voltage_sensor_->publish_state(w[23] * 0.1f);
  if (this->bulk_charge_voltage_sensor_) this->bulk_charge_voltage_sensor_->publish_state(w[24] * 0.1f);
  if (this->float_charge_voltage_sensor_) this->float_charge_voltage_sensor_->publish_state(w[25] * 0.1f);
  if (this->low_dc_cutoff_voltage_sensor_) this->low_dc_cutoff_voltage_sensor_->publish_state(w[26] * 0.1f);
  if (this->equalization_voltage_sensor_) this->equalization_voltage_sensor_->publish_state(w[27] * 0.1f);
  if (this->equalization_time_sensor_) this->equalization_time_sensor_->publish_state(w[28]);
  if (this->equalization_timeout_sensor_) this->equalization_timeout_sensor_->publish_state(w[29]);
}

void RWB1BLE::publish_block_4552_(const uint16_t *w, size_t count) {
  if (count < 6)
    return;
  if (this->equalization_interval_sensor_) this->equalization_interval_sensor_->publish_state(w[0]);

  const uint16_t flags_4553 = w[1];
  if (this->binary_on_battery_sensor_) this->binary_on_battery_sensor_->publish_state((flags_4553 & 0x0010) != 0);
  if (this->binary_ac_active_sensor_) this->binary_ac_active_sensor_->publish_state((flags_4553 & 0x0020) != 0);
  if (this->binary_load_enabled_sensor_) this->binary_load_enabled_sensor_->publish_state((flags_4553 & 0x0040) != 0);
  if (this->binary_grid_relay_sensor_) this->binary_grid_relay_sensor_->publish_state((flags_4553 & 0x0100) != 0);
  if (this->binary_charger_source_sensor_) this->binary_charger_source_sensor_->publish_state((flags_4553 & 0x0400) != 0);

  if (this->charger_status_sensor_)
    this->charger_status_sensor_->publish_state(this->charger_status_to_string_(w[3]));
  if (this->inverter_temperature_sensor_)
    this->inverter_temperature_sensor_->publish_state(w[5]);
}

void RWB1BLE::publish_block_4529_(const uint16_t *w, size_t count) {
  if (count < 2)
    return;
  const uint16_t fault = w[0];
  const uint16_t grid_flags = w[1];
  if (this->fault_code_sensor_) this->fault_code_sensor_->publish_state(fault);
  if (this->fault_description_sensor_)
    this->fault_description_sensor_->publish_state(this->fault_code_to_string_(fault));
  if (this->grid_connected_switch_sensor_)
    this->grid_connected_switch_sensor_->publish_state((grid_flags & 0x0100) ? 1.0f : 0.0f);
}

void RWB1BLE::publish_block_4563_(const uint16_t *w, size_t count) {
  if (count < 2)
    return;
  const float pv2_v = (w[0] * 0.1f) < 5.0f ? 0.0f : (w[0] * 0.1f);
  if (this->pv2_voltage_sensor_) this->pv2_voltage_sensor_->publish_state(pv2_v);
  if (this->pv2_power_sensor_) this->pv2_power_sensor_->publish_state(w[1]);
  if (this->pv2_current_sensor_) {
    const float pv2_i = (pv2_v > 10.0f && w[1] > 0) ? (static_cast<float>(w[1]) / pv2_v) : 0.0f;
    this->pv2_current_sensor_->publish_state(pv2_i);
  }
  if (this->pv_total_power_sensor_ && this->pv_power_sensor_) {
    const float pv1 = this->pv_power_sensor_->state;
    if (!std::isnan(pv1)) {
      this->pv_total_power_sensor_->publish_state(static_cast<uint32_t>(pv1) + static_cast<uint32_t>(w[1]));
    }
  }
}

std::string RWB1BLE::status_code_to_string_(uint16_t code) {
  switch (code) {
    case 0: return "Power On";
    case 1: return "Test";
    case 2: return "Stand By";
    case 3: return "Invert Mode";
    case 4: return "Line Mode";
    case 5: return "Bypass";
    case 6: return "Fault Mode";
    case 7: return "ShutDown";
    default: {
      char buf[24];
      snprintf(buf, sizeof(buf), "Unknown (%u)", static_cast<unsigned>(code));
      return std::string(buf);
    }
  }
}

std::string RWB1BLE::battery_type_to_string_(uint16_t code) {
  switch (code) {
    case 0: return "AGM";
    case 1: return "FLD";
    case 2: return "USE";
    case 3: return "LIB";
    case 4: return "LIB-485";
    default: {
      char buf[24];
      snprintf(buf, sizeof(buf), "Type (%u)", static_cast<unsigned>(code));
      return std::string(buf);
    }
  }
}

std::string RWB1BLE::charger_priority_to_string_(uint16_t code) {
  switch (code) {
    case 0: return "CSO";
    case 1: return "SNU";
    case 2: return "OSO";
    default: {
      char buf[24];
      snprintf(buf, sizeof(buf), "Unknown (%u)", static_cast<unsigned>(code));
      return std::string(buf);
    }
  }
}

std::string RWB1BLE::charger_status_to_string_(uint16_t code) {
  switch (code) {
    case 0: return "Off";
    case 1: return "Idle";
    case 2: return "Active";
    case 10: return "Battery Not Connected";
    case 11: return "No Battery";
    default: {
      char buf[24];
      snprintf(buf, sizeof(buf), "Unknown (%u)", static_cast<unsigned>(code));
      return std::string(buf);
    }
  }
}

std::string RWB1BLE::output_source_priority_to_string_(uint16_t code) {
  switch (code) {
    case 0: return "USB";
    case 1: return "SUB";
    case 2: return "SBU";
    case 3: return "MKS";
    default: {
      char buf[24];
      snprintf(buf, sizeof(buf), "Unknown (%u)", static_cast<unsigned>(code));
      return std::string(buf);
    }
  }
}

std::string RWB1BLE::fault_code_to_string_(uint16_t code) {
  if (code == 0) return "No Fault";
  static const char *const FAULTS[16] = {
      "Fan Locked", "Over Temperature", "Battery Voltage High", "Battery Voltage Low",
      "Output Short Circuited", "Output Voltage High", "Overload Timeout", "Bus Voltage High",
      "Bus Soft Start Failed", "Main Relay Failed", "Over Current", "Bus Voltage Low",
      "Inverter Soft Start Failed", "Over DC Voltage in AC Output", "Battery Connection Open",
      "Current Sensor Failed",
  };
  std::string result;
  for (uint8_t bit = 0; bit < 16; bit++) {
    if (code & (1u << bit)) {
      if (!result.empty()) result += "; ";
      result += FAULTS[bit];
    }
  }
  return result;
}

std::string RWB1BLE::ac_input_range_to_string_(uint16_t code) {
  switch (code) {
    case 0: return "Appliances (90-280VAC)";
    case 1: return "UPS (170-280VAC)";
    default: {
      char buf[24];
      snprintf(buf, sizeof(buf), "Unknown (%u)", static_cast<unsigned>(code));
      return std::string(buf);
    }
  }
}

std::string RWB1BLE::output_freq_setting_to_string_(uint16_t code) {
  switch (code) {
    case 0: return "50 Hz";
    case 1: return "60 Hz";
    default: {
      char buf[24];
      snprintf(buf, sizeof(buf), "Unknown (%u)", static_cast<unsigned>(code));
      return std::string(buf);
    }
  }
}

void RWB1BLE::blink_activity_() {
  if (this->activity_led_ == nullptr) return;
  this->activity_led_->digital_write(true);
  this->set_timeout("activity_led", 100, [this]() { this->activity_led_->digital_write(false); });
}

uint16_t RWB1BLE::crc16_modbus_(const uint8_t *data, size_t length) {
  uint16_t crc = 0xFFFF;
  for (size_t i = 0; i < length; i++) {
    crc ^= data[i];
    for (uint8_t bit = 0; bit < 8; bit++)
      crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1;
  }
  return crc;
}

bool RWB1BLE::hex_to_bytes_(const std::string &hex, std::vector<uint8_t> &out) {
  if (hex.size() % 2 != 0) return false;
  out.clear();
  out.reserve(hex.size() / 2);
  auto nibble = [](char v) -> int {
    if (v >= '0' && v <= '9') return v - '0';
    if (v >= 'a' && v <= 'f') return v - 'a' + 10;
    if (v >= 'A' && v <= 'F') return v - 'A' + 10;
    return -1;
  };
  for (size_t i = 0; i < hex.size(); i += 2) {
    const int high = nibble(hex[i]);
    const int low = nibble(hex[i + 1]);
    if (high < 0 || low < 0) return false;
    out.push_back(static_cast<uint8_t>((high << 4) | low));
  }
  return true;
}

}  // namespace esphome::rwb1_ble