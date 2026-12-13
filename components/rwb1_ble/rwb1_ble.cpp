#include "rwb1_ble.h"

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include <esp_gattc_api.h>
#include <esp_gatt_defs.h>
#include <esp_random.h>
#include <mbedtls/aes.h>
#include <mbedtls/base64.h>
#include <mbedtls/md5.h>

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
static constexpr uint8_t ONCE_BLOCK_MAX_ATTEMPTS = 3;

struct PollBlock {
  uint16_t start;
  uint16_t count;
  bool once_per_connection;
};
static constexpr PollBlock POLL_BLOCKS[POLL_BLOCK_COUNT] = {
    {0x1195, 21, false},  // 4501–4521 оперативная телеметрия
    {0x11AA, 30, true},   // 4522–4551 паспорт/конфиг — 1 раз на соединение
    {0x11C8,  6, false},  // 4552–4557 interval, flags, charger_status, temperature
};
static_assert(sizeof(POLL_BLOCKS) / sizeof(POLL_BLOCKS[0]) == POLL_BLOCK_COUNT,
              "POLL_BLOCK_COUNT must match POLL_BLOCKS array size");

void RWB1BLE::setup() {
  BLEClientBase::setup();
  if (this->activity_led_ != nullptr) {
    this->activity_led_->setup();
    this->activity_led_->digital_write(false);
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
    const std::string key_input = this->dtu_id_ + "SEC_";
    if (mbedtls_md5(reinterpret_cast<const unsigned char *>(key_input.data()), key_input.size(), this->key_.data()) !=
        0) {
      ESP_LOGE(TAG, "Could not derive the local key");
      this->mark_failed();
      return;
    }
  }
  ESP_LOGI(TAG, "Read-only RWB1 BLE telemetry component started");
}

void RWB1BLE::set_key_hex(const std::string &key_hex) {
  this->key_hex_requested_ = true;
  std::vector<uint8_t> key;
  if (!this->hex_to_bytes_(key_hex, key)) {
    ESP_LOGE(TAG, "RWB1_AES_KEY_HEX is not valid hex (got %u chars)",
             static_cast<unsigned>(key_hex.size()));
    return;
  }
  if (key.size() != this->key_.size()) {
    ESP_LOGE(TAG, "RWB1_AES_KEY_HEX must be %u hex chars (16 bytes), got %u",
             static_cast<unsigned>(this->key_.size() * 2),
             static_cast<unsigned>(key_hex.size()));
    return;
  }
  std::copy(key.begin(), key.end(), this->key_.begin());
  this->key_configured_ = true;
}

void RWB1BLE::dump_config() {
  ESP_LOGCONFIG(TAG, "EASUN RWB1 BLE (read-only):");
  ESP_LOGCONFIG(TAG, "  Update interval: %lu ms", static_cast<unsigned long>(this->update_interval_));
  ESP_LOGCONFIG(TAG, "  Discovery: automatic by SSL_ prefix (backoff %lu ms)",
                static_cast<unsigned long>(CONNECT_BACKOFF_MS));
  ESP_LOGCONFIG(TAG, "  Key source: %s",
                this->key_hex_requested_ ? "explicit RWB1_AES_KEY_HEX" : "derived from dtu_id");
  ESP_LOGCONFIG(TAG, "  Configuration writes: disabled");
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
      auto *write = this->get_characteristic(espbt::ESPBTUUID::from_uint16(SERVICE_UUID),
                                             espbt::ESPBTUUID::from_uint16(WRITE_UUID));
      auto *notify = this->get_characteristic(espbt::ESPBTUUID::from_uint16(SERVICE_UUID),
                                              espbt::ESPBTUUID::from_uint16(NOTIFY_UUID));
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
      const auto status = esp_ble_gattc_register_for_notify(gattc_if, this->get_remote_bda(),
                                                            this->notify_handle_);
      if (status != ESP_OK) {
        ESP_LOGE(TAG, "Failed to register for notifications, status=%d", status);
        this->status_set_error();
        this->disconnect();
      }
      break;
    }
    case ESP_GATTC_REG_FOR_NOTIFY_EVT:
      if (param->reg_for_notify.handle == this->notify_handle_) {
        this->notify_registered_ = param->reg_for_notify.status == ESP_GATT_OK;
        if (this->notify_registered_) {
          ESP_LOGI(TAG, "RWB1 telemetry channel ready (first poll in %u ms)",
                   static_cast<unsigned>(FIRST_POLL_DELAY_MS));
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
      if (param->write.handle == this->write_handle_) {
        ESP_LOGD(TAG, "WRITE_CHAR: handle=0x%04X status=%d pending=%d",
                 param->write.handle, param->write.status, this->request_pending_);
        if (this->request_pending_) {
          if (param->write.status != ESP_GATT_OK) {
            ESP_LOGW(TAG, "Write fragment failed, status=%d", param->write.status);
            this->request_pending_ = false;
            this->tx_fragments_.clear();
            this->tx_index_ = 0;
            this->last_tx_ms_ = 0;
            this->rx_fragments_.clear();
            this->rx_total_ = 0;
            this->status_set_warning();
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
      }
      break;
    case ESP_GATTC_NOTIFY_EVT:
      if (param->notify.handle == this->notify_handle_) {
        ESP_LOGD(TAG, "NOTIFY_EVT: handle=0x%04X len=%u pending=%d",
                 param->notify.handle, param->notify.value_len, this->request_pending_);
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
      this->block_done_.fill(false);
      this->block_attempts_.fill(0);
      this->current_cmd_no_.fill('\0');
      break;
    default:
      break;
  }
  return true;
}

bool RWB1BLE::prepare_request_() {
  if (this->write_handle_ == 0)
    return false;

  size_t idx = POLL_BLOCK_COUNT;
  for (size_t i = 0; i < POLL_BLOCK_COUNT; i++) {
    if (POLL_BLOCKS[i].once_per_connection && !this->block_done_[i]) {
      idx = i;
      break;
    }
  }
  if (idx == POLL_BLOCK_COUNT) {
    for (size_t k = 0; k < POLL_BLOCK_COUNT; k++) {
      size_t j = (this->poll_block_index_ + k) % POLL_BLOCK_COUNT;
      if (!POLL_BLOCKS[j].once_per_connection) {
        idx = j;
        break;
      }
    }
  }
  if (idx == POLL_BLOCK_COUNT) {
    ESP_LOGW(TAG, "No block to poll — internal error (all blocks done?)");
    return false;
  }
  if (POLL_BLOCKS[idx].once_per_connection &&
      ++this->block_attempts_[idx] > ONCE_BLOCK_MAX_ATTEMPTS) {
    ESP_LOGW(TAG, "Block 0x%04X: %u attempts failed; skipping until reconnect",
             POLL_BLOCKS[idx].start, static_cast<unsigned>(ONCE_BLOCK_MAX_ATTEMPTS));
    this->block_done_[idx] = true;
    for (size_t k = 0; k < POLL_BLOCK_COUNT; k++) {
      size_t j = (this->poll_block_index_ + k) % POLL_BLOCK_COUNT;
      if (!POLL_BLOCKS[j].once_per_connection) {
        idx = j;
        break;
      }
    }
  }
  const PollBlock &blk = POLL_BLOCKS[idx];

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
  std::vector<uint8_t> encrypted(padded_length);
  std::array<uint8_t, 16> iv = this->key_;
  mbedtls_aes_context aes;
  mbedtls_aes_init(&aes);
  int result = mbedtls_aes_setkey_enc(&aes, this->key_.data(), 128);
  if (result == 0)
    result = mbedtls_aes_crypt_cbc(&aes, MBEDTLS_AES_ENCRYPT, padded.size(), iv.data(), padded.data(),
                                   encrypted.data());
  mbedtls_aes_free(&aes);
  if (result != 0) {
    ESP_LOGE(TAG, "Failed to encrypt request");
    return false;
  }

  size_t encoded_length = 0;
  std::vector<uint8_t> encoded(((encrypted.size() + 2) / 3) * 4 + 1);
  result = mbedtls_base64_encode(encoded.data(), encoded.size(), &encoded_length, encrypted.data(), encrypted.size());
  if (result != 0)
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
  this->request_pending_ = true;
  this->request_started_ = millis();
  ESP_LOGD(TAG, "Prepare request: block=0x%04X count=%u once=%d, mtu=%u, payload=%u, fragments=%u",
           blk.start, blk.count, static_cast<int>(blk.once_per_connection),
           mtu, static_cast<unsigned>(fragment_payload), static_cast<unsigned>(total));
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
             static_cast<unsigned>(this->tx_index_ + 1),
             static_cast<unsigned>(this->tx_fragments_.size()), status);
    this->request_pending_ = false;
    this->tx_fragments_.clear();
    this->tx_index_ = 0;
    this->last_tx_ms_ = 0;
    this->rx_fragments_.clear();
    this->rx_total_ = 0;
    this->status_set_warning();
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
    if (this->tx_index_ >= this->tx_fragments_.size()) {
      ESP_LOGD(TAG, "All %u fragments sent; waiting for notification",
               static_cast<unsigned>(this->tx_fragments_.size()));
    }
  }
}

void RWB1BLE::consume_fragment_(const uint8_t *data, size_t length) {
  if (!this->request_pending_) {
    ESP_LOGD(TAG, "Ignoring notification (%u bytes): no pending request", static_cast<unsigned>(length));
    return;
  }
  if (length < 3) {
    ESP_LOGW(TAG, "Notification too short: %u bytes", static_cast<unsigned>(length));
    return;
  }
  const uint8_t index = data[0];
  const uint8_t total = data[1];
  const uint8_t payload_length = data[2];
  ESP_LOGD(TAG, "RX fragment %u/%u, payload=%u", index, total, payload_length);
  if (index == 0 || total == 0 || total > MAX_RX_FRAGMENTS || index > total ||
      payload_length != length - 3) {
    ESP_LOGW(TAG, "Malformed fragment (index=%u, total=%u, payload=%u, len=%u), dropped",
             static_cast<unsigned>(index), static_cast<unsigned>(total),
             static_cast<unsigned>(payload_length), static_cast<unsigned>(length));
    return;
  }
  if (index == 1 || total != this->rx_total_) {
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
    ESP_LOGD(TAG, "Ignoring stale response; current request still pending");
    return;
  }
  if (result == DecryptResult::OK) {
    this->timeout_count_ = 0;
    if (this->publish_modbus_(frame)) {
      this->status_clear_warning();
      ESP_LOGV(TAG, "Telemetry validated: CRC valid");
      const size_t resp_regs = frame[2] / 2;
      for (size_t i = 0; i < POLL_BLOCK_COUNT; i++) {
        if (POLL_BLOCKS[i].count == resp_regs) {
          if (POLL_BLOCKS[i].once_per_connection) {
            this->block_done_[i] = true;
            ESP_LOGI(TAG, "Block 0x%04X (passport/config) received; will not re-poll until reconnect",
                     POLL_BLOCKS[i].start);
          } else {
            this->poll_block_index_ = static_cast<uint8_t>((i + 1) % POLL_BLOCK_COUNT);
          }
          break;
        }
      }
      this->blink_activity_();
    } else {
      ESP_LOGW(TAG, "Invalid Modbus frame (CRC mismatch or unexpected block)");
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

RWB1BLE::DecryptResult RWB1BLE::decrypt_response_(const std::vector<uint8_t> &message,
                                                  std::vector<uint8_t> &frame) {
  size_t decoded_length = 0;
  std::vector<uint8_t> encrypted((message.size() * 3) / 4 + 4);
  if (mbedtls_base64_decode(encrypted.data(), encrypted.size(), &decoded_length, message.data(), message.size()) != 0 ||
      decoded_length == 0 || decoded_length % 16 != 0)
    return DecryptResult::FAILED;
  encrypted.resize(decoded_length);

  std::vector<uint8_t> plaintext(encrypted.size());
  std::array<uint8_t, 16> iv = this->key_;
  mbedtls_aes_context aes;
  mbedtls_aes_init(&aes);
  int result = mbedtls_aes_setkey_dec(&aes, this->key_.data(), 128);
  if (result == 0)
    result = mbedtls_aes_crypt_cbc(&aes, MBEDTLS_AES_DECRYPT, encrypted.size(), iv.data(), encrypted.data(),
                                   plaintext.data());
  mbedtls_aes_free(&aes);
  if (result != 0)
    return DecryptResult::FAILED;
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
          ESP_LOGW(TAG, "Discarding stale response: CmdNo '%.*s' != '%s'",
                   static_cast<int>(cn_len), json.data() + cn_val, this->current_cmd_no_.data());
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
  return this->hex_to_bytes_(json.substr(value_start, end - value_start), frame)
             ? DecryptResult::OK
             : DecryptResult::FAILED;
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
    default:
      ESP_LOGW(TAG, "Unexpected register count: %u", static_cast<unsigned>(reg_count));
      return false;
  }
}
void RWB1BLE::publish_block_4501_(const uint16_t *words, size_t count) {
  if (count < 21)
    return;
  const float pv1_v = (words[3] * 0.1f) < 5.0f ? 0.0f : (words[3] * 0.1f);
  const float pv2_v = (words[14] * 0.1f) < 5.0f ? 0.0f : (words[14] * 0.1f);

  if (this->status_sensor_ != nullptr) this->status_sensor_->publish_state(words[0]);
  if (this->status_text_sensor_ != nullptr)
    this->status_text_sensor_->publish_state(this->status_code_to_string_(words[0]));
  if (this->grid_voltage_sensor_ != nullptr) this->grid_voltage_sensor_->publish_state(words[1] * 0.1f);
  if (this->grid_frequency_sensor_ != nullptr) this->grid_frequency_sensor_->publish_state(words[2] * 0.1f);
  if (this->pv_voltage_sensor_ != nullptr) this->pv_voltage_sensor_->publish_state(pv1_v);
  if (this->pv_current_sensor_ != nullptr) {
    const float pv_i = (pv1_v > 10.0f && words[4] > 0) ? (static_cast<float>(words[4]) / pv1_v) : 0.0f;
    this->pv_current_sensor_->publish_state(pv_i);
  }
  if (this->pv_power_sensor_ != nullptr) this->pv_power_sensor_->publish_state(words[4]);
  if (this->pv2_voltage_sensor_ != nullptr) this->pv2_voltage_sensor_->publish_state(pv2_v);
  if (this->pv2_current_sensor_ != nullptr) {
    const float pv2_i = (pv2_v > 10.0f && words[15] > 0) ? (static_cast<float>(words[15]) / pv2_v) : 0.0f;
    this->pv2_current_sensor_->publish_state(pv2_i);
  }
  if (this->pv2_power_sensor_ != nullptr) this->pv2_power_sensor_->publish_state(words[15]);
  if (this->pv_total_power_sensor_ != nullptr)
    this->pv_total_power_sensor_->publish_state(static_cast<uint32_t>(words[4]) + static_cast<uint32_t>(words[15]));
  if (this->battery_voltage_sensor_ != nullptr) this->battery_voltage_sensor_->publish_state(words[5] * 0.1f);
  if (this->battery_soc_sensor_ != nullptr) {
    float soc = static_cast<float>(words[6]);
    if (soc > 100.0f) soc = 100.0f;
    this->battery_soc_sensor_->publish_state(soc);
  }
  if (this->battery_charge_current_sensor_ != nullptr) this->battery_charge_current_sensor_->publish_state(words[7]);
  if (this->battery_discharge_current_sensor_ != nullptr)
    this->battery_discharge_current_sensor_->publish_state(words[8]);
  if (this->output_voltage_sensor_ != nullptr) this->output_voltage_sensor_->publish_state(words[9] * 0.1f);
  if (this->output_frequency_sensor_ != nullptr) this->output_frequency_sensor_->publish_state(words[10] * 0.1f);
  if (this->load_apparent_power_sensor_ != nullptr) this->load_apparent_power_sensor_->publish_state(words[11]);
  if (this->load_active_power_sensor_ != nullptr) this->load_active_power_sensor_->publish_state(words[12]);
  if (this->load_percent_sensor_ != nullptr) {
    float lp = static_cast<float>(words[13]);
    if (lp > 100.0f) lp = 100.0f;
    this->load_percent_sensor_->publish_state(lp);
  }
  if (this->dc_temperature_sensor_ != nullptr) this->dc_temperature_sensor_->publish_state(words[16] * 0.1f);
  if (this->fault_code_sensor_ != nullptr) this->fault_code_sensor_->publish_state(words[18]);
  if (this->rated_power_sensor_ != nullptr) this->rated_power_sensor_->publish_state(words[20]);
}

void RWB1BLE::publish_block_4522_(const uint16_t *w, size_t count) {
  if (count < 30)
    return;

  if (this->nominal_apparent_power_sensor_ != nullptr)
    this->nominal_apparent_power_sensor_->publish_state(w[0]);
  if (this->nominal_output_voltage_sensor_ != nullptr)
    this->nominal_output_voltage_sensor_->publish_state(w[1]);
  if (this->nominal_output_current_sensor_ != nullptr)
    this->nominal_output_current_sensor_->publish_state(w[2]);
  if (this->nominal_battery_voltage_sensor_ != nullptr)
    this->nominal_battery_voltage_sensor_->publish_state(w[3] * 0.1f);
  if (this->nominal_grid_voltage_sensor_ != nullptr)
    this->nominal_grid_voltage_sensor_->publish_state(w[4]);
  if (this->nominal_output_frequency_sensor_ != nullptr)
    this->nominal_output_frequency_sensor_->publish_state(w[5] * 0.1f);
  if (this->nominal_grid_current_sensor_ != nullptr)
    this->nominal_grid_current_sensor_->publish_state(w[6]);
  if (this->battery_pieces_sensor_ != nullptr)
    this->battery_pieces_sensor_->publish_state(w[7]);
  if (this->grid_connected_switch_sensor_ != nullptr)
    this->grid_connected_switch_sensor_->publish_state((w[8] & 0x0100) ? 1.0f : 0.0f);
  if (this->charger_source_priority_sensor_ != nullptr)
    this->charger_source_priority_sensor_->publish_state(this->charger_priority_to_string_(w[14]));
  if (this->output_source_priority_sensor_ != nullptr)
    this->output_source_priority_sensor_->publish_state(w[15]);
  if (this->output_source_priority_text_sensor_ != nullptr)
    this->output_source_priority_text_sensor_->publish_state(this->output_source_priority_to_string_(w[15]));
  if (this->battery_type_sensor_ != nullptr)
    this->battery_type_sensor_->publish_state(this->battery_type_to_string_(w[17]));
  if (this->max_charge_current_sensor_ != nullptr)
    this->max_charge_current_sensor_->publish_state(w[19]);
  if (this->max_ac_charge_current_sensor_ != nullptr)
    this->max_ac_charge_current_sensor_->publish_state(w[21]);
  if (this->back_to_grid_voltage_sensor_ != nullptr)
    this->back_to_grid_voltage_sensor_->publish_state(w[22] * 0.1f);
  if (this->back_to_battery_voltage_sensor_ != nullptr)
    this->back_to_battery_voltage_sensor_->publish_state(w[23] * 0.1f);
  if (this->bulk_charge_voltage_sensor_ != nullptr)
    this->bulk_charge_voltage_sensor_->publish_state(w[24] * 0.1f);
  if (this->float_charge_voltage_sensor_ != nullptr)
    this->float_charge_voltage_sensor_->publish_state(w[25] * 0.1f);
  if (this->low_dc_cutoff_voltage_sensor_ != nullptr)
    this->low_dc_cutoff_voltage_sensor_->publish_state(w[26] * 0.1f);
  if (this->equalization_voltage_sensor_ != nullptr)
    this->equalization_voltage_sensor_->publish_state(w[27] * 0.1f);
  if (this->equalization_time_sensor_ != nullptr)
    this->equalization_time_sensor_->publish_state(w[28]);
  if (this->equalization_timeout_sensor_ != nullptr)
    this->equalization_timeout_sensor_->publish_state(w[29]);
}

void RWB1BLE::publish_block_4552_(const uint16_t *w, size_t count) {
  if (count < 6)
    return;

  if (this->equalization_interval_sensor_ != nullptr)
    this->equalization_interval_sensor_->publish_state(w[0]);

  const uint16_t flags_4553 = w[1];
  if (this->binary_on_battery_sensor_ != nullptr)
    this->binary_on_battery_sensor_->publish_state((flags_4553 & 0x0010) != 0);
  if (this->binary_ac_active_sensor_ != nullptr)
    this->binary_ac_active_sensor_->publish_state((flags_4553 & 0x0020) != 0);
  if (this->binary_load_enabled_sensor_ != nullptr)
    this->binary_load_enabled_sensor_->publish_state((flags_4553 & 0x0040) != 0);
  if (this->binary_grid_relay_sensor_ != nullptr)
    this->binary_grid_relay_sensor_->publish_state((flags_4553 & 0x0100) != 0);
  if (this->binary_charger_source_sensor_ != nullptr)
    this->binary_charger_source_sensor_->publish_state((flags_4553 & 0x0400) != 0);

  if (this->charger_status_sensor_ != nullptr)
    this->charger_status_sensor_->publish_state(this->charger_status_to_string_(w[3]));

  if (this->inverter_temperature_sensor_ != nullptr)
    this->inverter_temperature_sensor_->publish_state(w[5]);
}

std::string RWB1BLE::status_code_to_string_(uint16_t code) {
  switch (code) {
    case 0: return "Power On";
    case 1: return "Standby";
    case 2: return "Line / Grid";
    case 3: return "Battery";
    case 4: return "Bypass";
    case 5: return "Fault";
    case 6: return "Charging";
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

void RWB1BLE::blink_activity_() {
  if (this->activity_led_ == nullptr)
    return;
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
  if (hex.size() % 2 != 0)
    return false;
  out.clear();
  out.reserve(hex.size() / 2);
  auto nibble = [](char value) -> int {
    if (value >= '0' && value <= '9') return value - '0';
    if (value >= 'a' && value <= 'f') return value - 'a' + 10;
    if (value >= 'A' && value <= 'F') return value - 'A' + 10;
    return -1;
  };
  for (size_t i = 0; i < hex.size(); i += 2) {
    const int high = nibble(hex[i]);
    const int low = nibble(hex[i + 1]);
    if (high < 0 || low < 0)
      return false;
    out.push_back(static_cast<uint8_t>((high << 4) | low));
  }
  return true;
}

}  // namespace esphome::rwb1_ble