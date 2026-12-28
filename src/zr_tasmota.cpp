// SPDX-License-Identifier: GPL-3.0-or-later
#include "zr_tasmota.h"

#include <string.h>

// TSettings offsets (tasmota/include/tasmota_types.h, 13.4.0).
static const size_t SETTINGS_SIZE = 4096;
static const size_t OFF_CFG_HOLDER = 0x000;
static const size_t OFF_CFG_SIZE = 0x002;
static const size_t OFF_SAVE_FLAG = 0x004;
static const size_t OFF_VERSION = 0x008;
static const size_t OFF_TEXT_POOL = 0x017;
static const size_t TEXT_POOL_SIZE = 699;
static const size_t OFF_CRC32 = 0xFFC;
// SettingsTextIndex order (tasmota/include/tasmota.h).
enum { SET_OTAURL, SET_MQTTPREFIX1, SET_MQTTPREFIX2, SET_MQTTPREFIX3, SET_STASSID1, SET_STASSID2,
       SET_STAPWD1, SET_STAPWD2, SET_HOSTNAME };

static uint32_t rd16(const uint8_t *p) { return p[0] | (p[1] << 8); }
static uint32_t rd32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t crc32_tasmota(const uint8_t *bytes, size_t size) {
  uint32_t crc = 0;
  while (size--) {
    crc ^= *bytes++;
    for (int j = 0; j < 8; j++) crc = (crc >> 1) ^ (-(int32_t)(crc & 1) & 0xEDB88320u);
  }
  return ~crc;
}

static void copy_text(char *dst, size_t cap, const char *src, size_t n) {
  if (n >= cap) n = cap - 1;
  memcpy(dst, src, n);
  dst[n] = '\0';
}

bool tasmota_parse(const uint8_t *s, size_t len, TasmotaWifi *out) {
  if (len < SETTINGS_SIZE) return false;
  uint32_t holder = rd16(s + OFF_CFG_HOLDER);
  if (holder == 0xFFFF || holder == 0) return false;
  if (rd16(s + OFF_CFG_SIZE) != SETTINGS_SIZE) return false;
  uint32_t version = rd32(s + OFF_VERSION);
  if (version < 0x09000000u || version == 0xFFFFFFFFu) return false;
  if (crc32_tasmota(s, SETTINGS_SIZE - 4) != rd32(s + OFF_CRC32)) return false;

  memset(out, 0, sizeof(*out));
  const char *pool = (const char *)s + OFF_TEXT_POOL;
  size_t pos = 0;
  for (int index = 0; index <= SET_HOSTNAME; index++) {
    size_t start = pos;
    while (pos < TEXT_POOL_SIZE && pool[pos]) pos++;
    if (pos >= TEXT_POOL_SIZE) return false;  // unterminated pool
    size_t n = pos - start;
    switch (index) {
      case SET_STASSID1: copy_text(out->ssid[0], sizeof(out->ssid[0]), pool + start, n); break;
      case SET_STASSID2: copy_text(out->ssid[1], sizeof(out->ssid[1]), pool + start, n); break;
      case SET_STAPWD1: copy_text(out->password[0], sizeof(out->password[0]), pool + start, n); break;
      case SET_STAPWD2: copy_text(out->password[1], sizeof(out->password[1]), pool + start, n); break;
      case SET_HOSTNAME: copy_text(out->hostname, sizeof(out->hostname), pool + start, n); break;
      default: break;
    }
    pos++;  // skip the terminator
  }
  out->version = version;
  out->save_flag = rd32(s + OFF_SAVE_FLAG);
  out->crc = rd32(s + OFF_CRC32);
  return out->ssid[0][0] || out->ssid[1][0];
}

#ifdef ARDUINO
#include <Arduino.h>

uint32_t tasmota_read_wifi(TasmotaWifi *out) {
  uint8_t *buf = (uint8_t *)malloc(SETTINGS_SIZE);
  if (!buf) return 0;
  uint32_t flash = ESP.getFlashChipRealSize();
  uint32_t candidates[9];
  size_t n = 0;
  if (flash >= 0x100000) candidates[n++] = flash - 0x5000;  // EEPROM sector: settings during an upload
  for (uint32_t sector = 0xFD; sector >= 0xF7; sector--) candidates[n++] = sector * 0x1000;

  uint32_t found = 0;
  TasmotaWifi t;
  for (size_t i = 0; i < n; i++) {
    if (!ESP.flashRead(candidates[i], (uint32_t *)buf, SETTINGS_SIZE)) continue;
    if (!tasmota_parse(buf, SETTINGS_SIZE, &t)) continue;
    if (!found || t.save_flag > out->save_flag) {
      *out = t;
      found = candidates[i];
    }
  }
  memset(buf, 0, SETTINGS_SIZE);
  free(buf);
  memset(&t, 0, sizeof(t));
  return found;
}
#endif
