// SPDX-License-Identifier: GPL-3.0-or-later
// Reading the Wi-Fi settings Tasmota left behind, so the first start after
// the switch joins the same network. When Tasmota takes an upload it saves
// its settings to the core's EEPROM sector (flash size - 0x5000, 0x1FB000
// on 2 MB), outside the range the upload is staged in and copied to; its
// rotating copies at 0xF7000-0xFD000 are tried as well. Each candidate is
// a 4096-byte TSettings (Tasmota 9 or later) checked by its CRC32.
#pragma once
#include <stddef.h>
#include <stdint.h>

struct TasmotaWifi {
  char ssid[2][33];
  char password[2][65];
  char hostname[33];
  uint32_t version;    // Tasmota version, 0xMMmmrrbb
  uint32_t save_flag;  // Tasmota's save counter
};

// Parses one 4096-byte settings sector; false when it isn't valid Tasmota settings.
bool tasmota_parse(const uint8_t *sector, size_t len, TasmotaWifi *out);

#ifdef ARDUINO
// Reads the candidates from flash and keeps the newest valid one.
// Returns the flash address it came from, or 0 when none was valid.
uint32_t tasmota_read_wifi(TasmotaWifi *out);
#endif
