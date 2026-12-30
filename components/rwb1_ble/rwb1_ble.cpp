#include "rwb1_ble.h"

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

#include <esp_gattc_api.h>
#include <esp_gatt_defs.h>
#include <esp_random.h>
#include <psa/crypto.h>

namespace esphome::rwb1_ble {

static const char *const TAG = "rwb1_ble";
static constexpr uint16_t SERVICE_UUID = 0xFEE7;
static constexpr uint16_t WRITE_UUID = 0xFED5;
static constexpr uint16_t INDICATE_UUID = 0xFED6;

static constexpr uint32_t REQUEST_TIMEOUT_MIN_MS = 10000;
static constexpr uint32_t CONNECT_BACKOFF_MS = 5000;
static constexpr uint8_t MAX_RX_FRAGMENTS = 32;
static constexpr uint32_t FIRST_POLL_DELAY_MS = 500;

static const char B64_TABLE[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

// ============================================================================
// Base64 inline (Mbed TLS 4.0 removed mbedtls/base64.h)
// ============================================================================
static void base64_encode_raw(const uint8_t *in, size_t in_len, std::vector<uint8_t> &out) {
  out.clear();
  out.reserve(((in_len + 2) / 3) * 4);
  for (size_t i = 0; i < in_len; i += 3) {
    uint32_t v = static_cast<uint32_t>(in[i]) << 16;
    if (i + 1 < in_len) v |= static_cast<uint32_t>(in[i + 1]) << 8;
    if (i + 2 < in_len) v |= static_cast<uint32_t>(in[i + 2]);
    out.push_back(static_cast<uint8_t>(B64_TABLE[(v >> 18) & 0x3F]));
    out.push_back(static_cast<uint8_t>(B64_TABLE[(v >> 12) & 0x3F]));
    out.push_back(static_cast<uint8_t>(i + 1 < in_len ? B64_TABLE[(v >> 6) & 0x3F] : '='));
    out.push_back(static_cast<uint8_t>(i + 2 < in_len ? B64_TABLE[v & 0x3F] : '='));
  }
}

static bool base64_decode_raw(const uint8_t *in, size_t in_len, std::vector<uint8_t> &out) {
  auto nib = [](char c) -> int {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
  };
  out.clear();
  out.reserve((in_len * 3) / 4);
  uint32_t v = 0;
  int bits = 0;
  for (size_t i = 0; i < in_len; i++) {
    char c = static_cast<char>(in[i]);
    if (c == '=') break;
    if (c == '\r' || c == '\n' || c == ' ') continue;
    int n = nib(c);
    if (n < 0) return false;
    v = (v << 6) | static_cast<uint32_t>(n);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<uint8_t>((v >> bits) & 0xFF));
    }
  }
  return true;
}

// ============================================================================
// Setup
// ============================================================================
void RWB1BLE::setup() {
  BLEClientBase::setup();
  if (this->activity_led_ != nullptr) {
    this->activity_led_->setup();
    this->activity_led_->digital_write(false);
  }

  psa_status_t pst = psa_crypto_init();
  if (pst != PSA_SUCCESS) {
    ESP_LOGE(TAG, "PSA crypto init failed (status=%d)", static_cast<int>(pst));
    this->mark_failed();
    return;
  }

  if (!this->key_configured_) {
    if (this->dtu_id_.empty()) {
      ESP_LOGE(TAG, "dtu_id is required when no explicit key is configured");
      this->mark_failed();
      return;
    }
    const std::string key_input = this->dtu_id_ + "SEC_";

    psa_hash_operation_t hop = PSA_HASH_OPERATION_INIT;
    psa_status_t st = psa_hash_setup(&hop, PSA_ALG_MD5);
    if (st == PSA_SUCCESS) {
      st = psa_hash_update(&hop, reinterpret_cast<const uint8_t *>(key_input.data()), key_input.size());
    }
    size_t hash_len = 0;
    if (st == PSA_SUCCESS) {
      st = psa_hash_finish(&hop, this->key_.data(), this->key_.size(), &hash_len);
    } else {
      psa_hash_abort(&hop);
    }
    if (st != PSA_SUCCESS || hash_len != this->key_.size()) {
      ESP_LOGE(TAG, "Could not derive local key via PSA MD5 (status=%d, len=%zu)",
               static_cast<int>(st), hash_len);
      this->mark_failed();
      return;
    }
  }

  if (this->aes_key_id_ != 0) {
    psa_destroy_key(this->aes_key_id_);
    this->aes_key_id_ = 0;
  }

  psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
  psa_set_key_type(&attr, PSA_KEY_TYPE_AES);
  psa_set_key_bits(&attr, 128);
  psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_ENCRYPT | PSA_KEY_USAGE_DECRYPT);
  psa_set_key_algorithm(&attr, PSA_ALG_CBC_NO_PADDING);
  psa_status_t ist = psa_import_key(&attr, this->key_.data(), this->key_.size(), &this->aes_key_id_);
  psa_reset_key_attributes(&attr);
  if (ist != PSA_SUCCESS) {
    ESP_LOGE(TAG, "Failed to import AES key into PSA (status=%d)", static_cast<int>(ist));
    this->mark_failed();
    return;
  }

  ESP_LOGI(TAG, "Read-only RWB1 BLE telemetry component started");
}

void RWB1BLE::set_key_hex(const std::string &key_hex) {
  std::vector<uint8_t> key;
  if (this->hex_to_bytes_(key_hex, key) && key.size() == this->key_.size()) {
    std::copy(key.begin(), key.end(), this->key_.begin());
    this->key_configured_ = true;
  }
}

void RWB1BLE::dump_config() {
  ESP_LOGCONFIG(TAG, "EASUN RWB1 BLE (read-only):");
  ESP_LOGCONFIG(TAG, "  Update interval: %lu ms", static_cast<unsigned long>(this->update_interval_));
  ESP_LOGCONFIG(TAG, "  Discovery: automatic by SSL_ prefix (backoff %lu ms)",
                static_cast<unsigned long>(CONNECT_BACKOFF_MS));
  ESP_LOGCONFIG(TAG, "  Configuration writes: disabled");
  ESP_LOGCONFIG(TAG, "  Crypto: PSA Crypto (Mbed TLS 4.x)");
  ESP_LOGCONFIG(TAG, "  Poll schedule:");
  for (size_t i = 0; i < POLL_BLOCK_COUNT; i++) {
    const auto &blk = POLL_BLOCKS[i];
    if (blk.once) {
      ESP_LOGCONFIG(TAG, "    [%u] 0x%04X x %u — once after connect (retry every %lu ms)",
                    static_cast<unsigned>(i), blk.start, blk.count,
                    static_cast<unsigned long>(blk.interval_ms));
    } else {
      uint32_t interval = blk.interval_ms == 0 ? this->update_interval_ : blk.interval_ms;
      ESP_LOGCONFIG(TAG, "    [%u] 0x%04X x %u — every %lu ms",
                    static_cast<unsigned>(i), blk.start, blk.count,
                    static_cast<unsigned long>(interval));
    }
  }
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

int8_t RWB1BLE::find_next_due_block_(uint32_t now) const {
  int8_t best = -1;
  uint32_t oldest_last = UINT32_MAX;
  for (size_t i = 0; i < POLL_BLOCK_COUNT; i++) {
    const auto &blk = POLL_BLOCKS[i];
    if (blk.once && this->poll_block_polled_[i]) continue;
    uint32_t interval = (blk.interval_ms == 0) ? this->update_interval_ : blk.interval_ms;
    uint32_t last = this->poll_block_last_at_[i];
    if (last != 0 && (now - last) < interval) continue;
    if (best < 0 || last < oldest_last) {
      best = static_cast<int8_t>(i);
      oldest_last = last;
    }
  }
  return best;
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
    this->rx_fragments_.clear();
    this->rx_total_ = 0;
    const uint32_t ts = millis();
    this->poll_block_last_at_[this->poll_block_index_] = ts ? ts : 1;
    this->status_set_warning();
    if (++this->timeout_count_ >= 3) {
      ESP_LOGW(TAG, "Too many BLE timeouts, forcing reconnect");
      this->timeout_count_ = 0;
      this->disconnect();
    }
  }

  if (this->state() == espbt::ClientState::ESTABLISHED && this->notify_registered_ && !this->request_pending_) {
    if (this->channel_ready_at_ != 0 && now - this->channel_ready_at_ < FIRST_POLL_DELAY_MS)
      return;
    int8_t next = this->find_next_due_block_(now);
    if (next >= 0) {
      this->poll_block_index_ = static_cast<uint8_t>(next);
      if (this->prepare_request_()) {
        this->send_next_fragment_();
      }
    }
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
      auto *indicate = this->get_characteristic(espbt::ESPBTUUID::from_uint16(SERVICE_UUID),
                                                espbt::ESPBTUUID::from_uint16(INDICATE_UUID));
      if (write == nullptr || indicate == nullptr) {
        ESP_LOGE(TAG, "FED5/FED6 characteristics not found");
        this->status_set_error();
        this->disconnect();
        break;
      }
      this->write_handle_ = write->handle;
      this->indicate_handle_ = indicate->handle;
      ESP_LOGI(TAG, "FED5 handle=0x%04X props=0x%02X, FED6 handle=0x%04X props=0x%02X",
               write->handle, write->properties, indicate->handle, indicate->properties);
      if ((write->properties & ESP_GATT_CHAR_PROP_BIT_WRITE) == 0 &&
          (write->properties & ESP_GATT_CHAR_PROP_BIT_WRITE_NR) != 0) {
        this->write_type_ = ESP_GATT_WRITE_TYPE_NO_RSP;
        ESP_LOGI(TAG, "FED5 only supports WRITE_NR; using no-response writes");
      } else {
        this->write_type_ = ESP_GATT_WRITE_TYPE_RSP;
        ESP_LOGI(TAG, "FED5 supports WRITE_RSP; using acknowledged writes");
      }
      const auto status = esp_ble_gattc_register_for_notify(gattc_if, this->get_remote_bda(),
                                                            this->indicate_handle_);
      if (status != ESP_OK) {
        ESP_LOGE(TAG, "Failed to enable indications, status=%d", status);
        this->status_set_error();
        this->disconnect();
      }
      break;
    }
    case ESP_GATTC_REG_FOR_NOTIFY_EVT:
      if (param->reg_for_notify.handle == this->indicate_handle_) {
        this->notify_registered_ = param->reg_for_notify.status == ESP_GATT_OK;
        if (this->notify_registered_) {
          ESP_LOGI(TAG, "RWB1 telemetry channel ready (first poll in %u ms)",
                   static_cast<unsigned>(FIRST_POLL_DELAY_MS));
          this->channel_ready_at_ = millis();
        } else {
          ESP_LOGE(TAG, "Failed to register for indications, status=%d", param->reg_for_notify.status);
          this->status_set_error();
          this->disconnect();
        }
      }
      break;
    case ESP_GATTC_WRITE_CHAR_EVT:
      if (param->write.handle == this->write_handle_) {
        ESP_LOGI(TAG, "WRITE_CHAR: handle=0x%04X status=%d pending=%d",
                 param->write.handle, param->write.status, this->request_pending_);
        if (this->request_pending_) {
          if (param->write.status != ESP_GATT_OK) {
            ESP_LOGW(TAG, "Write fragment failed, status=%d", param->write.status);
            this->request_pending_ = false;
            this->tx_fragments_.clear();
            this->tx_index_ = 0;
            this->status_set_warning();
          } else {
            this->send_next_fragment_();
          }
        }
      }
      break;
    case ESP_GATTC_NOTIFY_EVT:
      if (param->notify.handle == this->indicate_handle_) {
        ESP_LOGI(TAG, "NOTIFY_EVT: handle=0x%04X len=%u pending=%d",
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
      this->channel_ready_at_ = 0;
      this->last_cmd_no_[0] = '\0';
      this->timeout_count_ = 0;
      this->write_handle_ = 0;
      this->indicate_handle_ = 0;
      this->tx_fragments_.clear();
      this->tx_index_ = 0;
      this->rx_fragments_.clear();
      this->rx_total_ = 0;
      this->poll_block_index_ = 0;
      for (size_t i = 0; i < POLL_BLOCK_COUNT; i++) {
        this->poll_block_last_at_[i] = 0;
        this->poll_block_polled_[i] = false;
      }
      break;
    default:
      break;
  }
  return true;
}

bool RWB1BLE::prepare_request_() {
  if (this->write_handle_ == 0)
    return false;

  static constexpr char ALPHANUM[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
  static constexpr uint32_t CHARSET = sizeof(ALPHANUM) - 1;
  char cmd_no[5];
  const uint32_t reject_limit = UINT32_MAX - (UINT32_MAX % CHARSET);
  for (size_t i = 0; i < 4; i++) {
    uint32_t r;
    do { r = esp_random(); } while (r >= reject_limit);
    cmd_no[i] = ALPHANUM[r % CHARSET];
  }
  cmd_no[4] = '\0';
  memcpy(this->last_cmd_no_, cmd_no, 5);

  const PollBlock &blk = POLL_BLOCKS[this->poll_block_index_];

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
      req_hex, cmd_no);
  if (json_length <= 0 || static_cast<size_t>(json_length) >= sizeof(json))
    return false;

  const size_t padded_length = ((static_cast<size_t>(json_length) + 15) / 16) * 16;
  std::vector<uint8_t> padded(padded_length, 0);
  memcpy(padded.data(), json, json_length);

  std::vector<uint8_t> encrypted(padded_length + 16);
  std::array<uint8_t, 16> iv = this->key_;
  size_t enc_len = 0;

  psa_cipher_operation_t cop = PSA_CIPHER_OPERATION_INIT;
  psa_status_t cst = psa_cipher_encrypt_setup(&cop, this->aes_key_id_, PSA_ALG_CBC_NO_PADDING);
  if (cst == PSA_SUCCESS) {
    cst = psa_cipher_set_iv(&cop, iv.data(), iv.size());
  }
  if (cst == PSA_SUCCESS) {
    size_t upd_len = 0;
    cst = psa_cipher_update(&cop, padded.data(), padded.size(),
                            encrypted.data(), encrypted.size(), &upd_len);
    enc_len += upd_len;
  }
  if (cst == PSA_SUCCESS) {
    size_t fin_len = 0;
    cst = psa_cipher_finish(&cop, encrypted.data() + enc_len,
                            encrypted.size() - enc_len, &fin_len);
    enc_len += fin_len;
  }
  psa_cipher_abort(&cop);
  if (cst != PSA_SUCCESS || enc_len != padded_length) {
    ESP_LOGE(TAG, "PSA AES-CBC encrypt failed (status=%d, out_len=%zu, expected=%zu)",
             static_cast<int>(cst), enc_len, padded_length);
    return false;
  }
  encrypted.resize(enc_len);

  std::vector<uint8_t> encoded;
  base64_encode_raw(encrypted.data(), encrypted.size(), encoded);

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
  this->request_pending_ = true;
  this->request_started_ = millis();
  ESP_LOGI(TAG, "Prepare request: block=0x%04X count=%u, mtu=%u, payload=%u, fragments=%u",
           blk.start, blk.count, mtu, static_cast<unsigned>(fragment_payload),
           static_cast<unsigned>(total));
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
    this->status_set_warning();
  } else {
    this->tx_index_++;
    this->blink_activity_();
    if (this->tx_index_ >= this->tx_fragments_.size()) {
      ESP_LOGI(TAG, "All %u fragments sent; waiting for indication",
               static_cast<unsigned>(this->tx_fragments_.size()));
    }
  }
}

void RWB1BLE::consume_fragment_(const uint8_t *data, size_t length) {
  if (!this->request_pending_) {
    ESP_LOGD(TAG, "Ignoring indication (%u bytes): no pending request", static_cast<unsigned>(length));
    return;
  }
  if (length < 3) {
    ESP_LOGW(TAG, "Indication too short: %u bytes", static_cast<unsigned>(length));
    return;
  }
  const uint8_t index = data[0];
  const uint8_t total = data[1];
  const uint8_t payload_length = data[2];
  ESP_LOGD(TAG, "RX fragment %u/%u, payload=%u", index, total, payload_length);
  if (index == 0 || total == 0 || total > MAX_RX_FRAGMENTS || index > total || payload_length != length - 3)
    return;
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
  if (this->decrypt_response_(message, frame)) {
    this->timeout_count_ = 0;
    const uint32_t ts = this->request_started_ ? this->request_started_ : millis();
    this->poll_block_last_at_[this->poll_block_index_] = ts ? ts : 1;
    if (this->publish_modbus_(frame)) {
      this->status_clear_warning();
      ESP_LOGV(TAG, "Telemetry validated: CRC valid");
      this->poll_block_polled_[this->poll_block_index_] = true;
      this->blink_activity_();
    } else {
      ESP_LOGW(TAG, "Invalid Modbus frame (CRC mismatch or unexpected block)");
      this->status_set_warning();
    }
    this->request_pending_ = false;
    this->tx_fragments_.clear();
    this->tx_index_ = 0;
  } else {
    ESP_LOGW(TAG, "Invalid or stale RWB1 response; keeping request pending until timeout");
    this->status_set_warning();
  }
}

bool RWB1BLE::decrypt_response_(const std::vector<uint8_t> &message, std::vector<uint8_t> &frame) {
  std::vector<uint8_t> encrypted;
  if (!base64_decode_raw(message.data(), message.size(), encrypted) ||
      encrypted.empty() || encrypted.size() % 16 != 0)
    return false;

  std::vector<uint8_t> plaintext(encrypted.size() + 16);
  std::array<uint8_t, 16> iv = this->key_;
  size_t dec_len = 0;

  psa_cipher_operation_t cop = PSA_CIPHER_OPERATION_INIT;
  psa_status_t cst = psa_cipher_decrypt_setup(&cop, this->aes_key_id_, PSA_ALG_CBC_NO_PADDING);
  if (cst == PSA_SUCCESS) {
    cst = psa_cipher_set_iv(&cop, iv.data(), iv.size());
  }
  if (cst == PSA_SUCCESS) {
    size_t upd_len = 0;
    cst = psa_cipher_update(&cop, encrypted.data(), encrypted.size(),
                            plaintext.data(), plaintext.size(), &upd_len);
    dec_len += upd_len;
  }
  if (cst == PSA_SUCCESS) {
    size_t fin_len = 0;
    cst = psa_cipher_finish(&cop, plaintext.data() + dec_len,
                            plaintext.size() - dec_len, &fin_len);
    dec_len += fin_len;
  }
  psa_cipher_abort(&cop);
  if (cst != PSA_SUCCESS) {
    ESP_LOGW(TAG, "PSA AES-CBC decrypt failed (status=%d)", static_cast<int>(cst));
    return false;
  }
  plaintext.resize(dec_len);

  while (!plaintext.empty() && plaintext.back() == 0)
    plaintext.pop_back();
  const std::string json(plaintext.begin(), plaintext.end());
  if (json.find("\"CID\":30025") == std::string::npos || json.find("\"RC\":0") == std::string::npos) {
    ESP_LOGW(TAG, "RWB1 rejected command: %.160s", json.c_str());
    return false;
  }
  if (this->last_cmd_no_[0] != '\0' && json.find("\"CmdNo\"") != std::string::npos) {
    std::string expected = std::string("\"CmdNo\":\"") + this->last_cmd_no_ + "\"";
    if (json.find(expected) == std::string::npos) {
      ESP_LOGW(TAG, "Ignoring stale RWB1 response (CmdNo mismatch)");
      return false;
    }
  }
  const std::string marker = "\"Rsp\":\"";
  const size_t start = json.find(marker);
  if (start == std::string::npos)
    return false;
  const size_t value_start = start + marker.size();
  const size_t end = json.find('"', value_start);
  if (end == std::string::npos)
    return false;
  return this->hex_to_bytes_(json.substr(value_start, end - value_start), frame);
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
    case 8:
      this->publish_block_hlg6_(words.data(), reg_count);
      return true;
    case 23:
      this->publish_block_4529_(words.data(), reg_count);
      return true;
    case 10:
      this->publish_block_4552_(words.data(), reg_count);
      return true;
    default:
      ESP_LOGW(TAG, "Unexpected register count: %u", static_cast<unsigned>(reg_count));
      return false;
  }
}

// ============================================================================
// Block 0: PS4Z 4501–4521 (21 words) — fast
// ============================================================================
void RWB1BLE::publish_block_4501_(const uint16_t *words, size_t count) {
  if (count < 21)
    return;
  const float pv1_v = (words[3] * 0.1f) < 5.0f ? 0.0f : (words[3] * 0.1f);
  const float bat_v = (words[5] * 0.1f) < 10.0f ? 0.0f : (words[5] * 0.1f);

  if (this->status_sensor_) this->status_sensor_->publish_state(words[0]);
  if (this->status_text_sensor_)
    this->status_text_sensor_->publish_state(this->status_code_to_string_(words[0]));
  if (this->grid_voltage_sensor_) this->grid_voltage_sensor_->publish_state(words[1] * 0.1f);
  if (this->grid_frequency_sensor_) this->grid_frequency_sensor_->publish_state(words[2] * 0.1f);
  if (this->pv_voltage_sensor_) this->pv_voltage_sensor_->publish_state(pv1_v);
  if (this->pv_current_sensor_) {
    const float pv_i = (pv1_v > 10.0f && words[4] > 0) ? (static_cast<float>(words[4]) / pv1_v) : 0.0f;
    this->pv_current_sensor_->publish_state(pv_i);
  }
  if (this->pv_power_sensor_) this->pv_power_sensor_->publish_state(words[4]);

  if (this->pv2_voltage_sensor_) this->pv2_voltage_sensor_->publish_state(0.0f);
  if (this->pv2_current_sensor_) this->pv2_current_sensor_->publish_state(0.0f);
  if (this->pv2_power_sensor_) this->pv2_power_sensor_->publish_state(0.0f);
  if (this->pv_total_power_sensor_)
    this->pv_total_power_sensor_->publish_state(static_cast<uint32_t>(words[4]));

  if (this->battery_voltage_sensor_) this->battery_voltage_sensor_->publish_state(bat_v);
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
  if (this->dual_output_turn_off_voltage_sensor_)
    this->dual_output_turn_off_voltage_sensor_->publish_state(words[16] * 0.1f);
  if (this->main_cpu_version_sensor_)
    this->main_cpu_version_sensor_->publish_state(words[17]);
  if (this->fault_code_sensor_) this->fault_code_sensor_->publish_state(words[18]);
  if (this->pv_access_flag_sensor_)
    this->pv_access_flag_sensor_->publish_state(words[19] != 0);
  if (this->rated_power_sensor_) this->rated_power_sensor_->publish_state(words[20]);
}

// ============================================================================
// Block 1: hlg6 4521–4528 (8 words) — once after connect
// ============================================================================
void RWB1BLE::publish_block_hlg6_(const uint16_t *w, size_t count) {
  if (count < 8)
    return;
  if (this->rated_power_sensor_) this->rated_power_sensor_->publish_state(w[0]);
  if (this->nominal_apparent_power_sensor_) this->nominal_apparent_power_sensor_->publish_state(w[1]);
  if (this->nominal_output_voltage_sensor_) this->nominal_output_voltage_sensor_->publish_state(w[2]);
  if (this->nominal_output_current_sensor_) this->nominal_output_current_sensor_->publish_state(w[3]);
  if (this->nominal_battery_voltage_sensor_) this->nominal_battery_voltage_sensor_->publish_state(w[4] * 0.1f);
  if (this->nominal_grid_voltage_sensor_) this->nominal_grid_voltage_sensor_->publish_state(w[5]);
  if (this->nominal_output_frequency_sensor_) this->nominal_output_frequency_sensor_->publish_state(w[6] * 0.1f);
  if (this->nominal_grid_current_sensor_) this->nominal_grid_current_sensor_->publish_state(w[7]);
}

// ============================================================================
// Block 2: settings 4529–4551 (23 words) — every 10 min
// ============================================================================
void RWB1BLE::publish_block_4529_(const uint16_t *w, size_t count) {
  if (count < 23)
    return;

  if (this->battery_pieces_sensor_) this->battery_pieces_sensor_->publish_state(w[0]);
  ESP_LOGD(TAG, "RAW 4529-4534: [%u,%u,%u,%u,%u,%u]", w[0], w[1], w[2], w[3], w[4], w[5]);

  const uint16_t mask_4535 = w[6];
  if (this->buzzer_function_sensor_) this->buzzer_function_sensor_->publish_state(mask_4535 & 0x0001);
  if (this->lcd_back_lighting_sensor_) this->lcd_back_lighting_sensor_->publish_state(mask_4535 & 0x0004);
  if (this->overload_restart_sensor_) this->overload_restart_sensor_->publish_state(mask_4535 & 0x0008);
  if (this->over_temperature_restart_sensor_) this->over_temperature_restart_sensor_->publish_state(mask_4535 & 0x0010);
  if (this->beep_primary_source_fail_sensor_) this->beep_primary_source_fail_sensor_->publish_state(mask_4535 & 0x0020);
  if (this->auto_return_first_page_sensor_) this->auto_return_first_page_sensor_->publish_state(mask_4535 & 0x0040);
  if (this->overload_to_bypass_sensor_) this->overload_to_bypass_sensor_->publish_state(mask_4535 & 0x0080);
  if (this->record_fault_code_sensor_) this->record_fault_code_sensor_->publish_state(mask_4535 & 0x0100);
  if (this->battery_equalization_mode_sensor_) this->battery_equalization_mode_sensor_->publish_state(mask_4535 & 0x0200);

  if (this->charger_source_priority_sensor_)
    this->charger_source_priority_sensor_->publish_state(this->charger_priority_to_string_(w[7]));
  if (this->output_source_priority_sensor_)
    this->output_source_priority_sensor_->publish_state(this->output_source_priority_to_string_(w[8]));
  if (this->mains_input_range_sensor_)
    this->mains_input_range_sensor_->publish_state(this->mains_input_range_to_string_(w[9]));
  if (this->battery_type_sensor_)
    this->battery_type_sensor_->publish_state(this->battery_type_to_string_(w[10]));
  if (this->output_set_frequency_sensor_)
    this->output_set_frequency_sensor_->publish_state(w[11] == 0 ? 50.0f : 60.0f);
  if (this->max_charge_current_sensor_) this->max_charge_current_sensor_->publish_state(w[12]);
  if (this->output_set_voltage_sensor_) this->output_set_voltage_sensor_->publish_state(w[13]);
  if (this->max_ac_charge_current_sensor_) this->max_ac_charge_current_sensor_->publish_state(w[14]);
  if (this->back_to_grid_voltage_sensor_) this->back_to_grid_voltage_sensor_->publish_state(w[15] * 0.1f);
  if (this->back_to_battery_voltage_sensor_) this->back_to_battery_voltage_sensor_->publish_state(w[16] * 0.1f);
  if (this->bulk_charge_voltage_sensor_) this->bulk_charge_voltage_sensor_->publish_state(w[17] * 0.1f);
  if (this->float_charge_voltage_sensor_) this->float_charge_voltage_sensor_->publish_state(w[18] * 0.1f);
  if (this->low_dc_cutoff_voltage_sensor_) this->low_dc_cutoff_voltage_sensor_->publish_state(w[19] * 0.1f);
  if (this->equalization_voltage_sensor_) this->equalization_voltage_sensor_->publish_state(w[20] * 0.1f);
  if (this->equalization_time_sensor_) this->equalization_time_sensor_->publish_state(w[21]);
  if (this->equalization_timeout_sensor_) this->equalization_timeout_sensor_->publish_state(w[22]);
}

// ============================================================================
// Block 3: flags + switches 4552–4561 (10 words) — every 10 min
// ============================================================================
void RWB1BLE::publish_block_4552_(const uint16_t *w, size_t count) {
  if (count < 10)
    return;

  if (this->equalization_interval_sensor_) this->equalization_interval_sensor_->publish_state(w[0]);

  const uint16_t f4553 = w[1];
  if (this->binary_mppt_charge_active_sensor_) this->binary_mppt_charge_active_sensor_->publish_state(f4553 & 0x0004);
  if (this->binary_on_battery_sensor_) this->binary_on_battery_sensor_->publish_state(f4553 & 0x0010);
  if (this->binary_load_enabled_sensor_) this->binary_load_enabled_sensor_->publish_state(f4553 & 0x0040);
  if (this->binary_ac_active_sensor_) this->binary_ac_active_sensor_->publish_state(f4553 & 0x0100);
  if (this->binary_mains_connected_sensor_) this->binary_mains_connected_sensor_->publish_state(f4553 & 0x0400);
  if (this->binary_pv_working_sensor_) this->binary_pv_working_sensor_->publish_state(f4553 & 0x1000);

  if (this->binary_pv_active_sensor_) this->binary_pv_active_sensor_->publish_state(w[2] & 0x0002);
  if (this->charger_status_sensor_)
    this->charger_status_sensor_->publish_state(this->charger_status_to_string_(w[3]));
  if (this->start_balancing_sensor_) this->start_balancing_sensor_->publish_state(w[4] != 0);
  if (this->inverter_temperature_sensor_) this->inverter_temperature_sensor_->publish_state(w[5]);

  ESP_LOGD(TAG, "RAW 4558-4559 reserve: [%u, %u]", w[6], w[7]);

  if (this->grid_connected_switch_sensor_)
    this->grid_connected_switch_sensor_->publish_state(w[8] == 0 ? 1.0f : 0.0f);
  if (this->led_pattern_switch_sensor_)
    this->led_pattern_switch_sensor_->publish_state(w[9] == 0 ? 1.0f : 0.0f);
}

// ============================================================================
// String maps
// ============================================================================
std::string RWB1BLE::status_code_to_string_(uint16_t code) {
  switch (code) {
    case 0: return "Power On";
    case 1: return "Test";
    case 2: return "Stand By";
    case 3: return "Invert";
    case 4: return "Line";
    case 5: return "Bypass";
    case 6: return "Fault";
    case 7: return "ShutDown";
    default: {
      char buf[24];
      snprintf(buf, sizeof(buf), "Unknown (%u)", code);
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
      snprintf(buf, sizeof(buf), "Type (%u)", code);
      return std::string(buf);
    }
  }
}

std::string RWB1BLE::charger_priority_to_string_(uint16_t code) {
  switch (code) {
    case 0: return "CSO";
    case 1: return "SNU";
    case 2:
    case 3: return "OSO";
    default: return "OSO";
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
      snprintf(buf, sizeof(buf), "Unknown (%u)", code);
      return std::string(buf);
    }
  }
}

std::string RWB1BLE::mains_input_range_to_string_(uint16_t code) {
  switch (code) {
    case 0: return "APL";
    case 1: return "UPS";
    default: {
      char buf[24];
      snprintf(buf, sizeof(buf), "Unknown (%u)", code);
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
      snprintf(buf, sizeof(buf), "Unknown (%u)", code);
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
