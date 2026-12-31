// SPDX-License-Identifier: GPL-3.0-or-later
#include "zr_settings.h"

#include <LittleFS.h>

extern "C" {
#include <spi_flash.h>
}

#include "zr_clear.h"
#include "zr_log.h"
#include "zr_names.h"

JsonDocument g_settings;

static const char *PATH = "/settings.json";
static const char *TMP = "/settings.tmp";

bool settings_begin() {
  if (!LittleFS.begin()) {
    zlog("boot", "file system not mountable, formatting");
    LittleFS.format();
    if (!LittleFS.begin()) {
      zlog("boot", "file system still not mountable");
      g_settings.to<JsonObject>();
      return false;
    }
  }
  File f = LittleFS.open(PATH, "r");
  if (!f) {
    g_settings.to<JsonObject>();
    return false;
  }
  DeserializationError err = deserializeJson(g_settings, f);
  f.close();
  if (err || !g_settings.is<JsonObject>()) {
    zlog("boot", "settings unreadable (%s), starting empty", err.c_str());
    g_settings.to<JsonObject>();
    return false;
  }
  return true;
}

bool settings_save() {
  g_settings.shrinkToFit();  // a change takes a whole pool of 1 KB, for good
  File f = LittleFS.open(TMP, "w");
  if (!f) return false;
  size_t n = serializeJson(g_settings, f);
  f.close();
  if (!n) return false;
  LittleFS.remove(PATH);
  return LittleFS.rename(TMP, PATH);
}

String settings_wifi_ssid() { return g_settings["wifi"]["ssid"] | ""; }
String settings_wifi_password() { return g_settings["wifi"]["password"] | ""; }

void settings_set_wifi(const String &ssid, const String &password) {
  // Through the document's own proxies: a JsonVariant taken from a missing
  // key is unbound, and to<JsonObject>() on it silently does nothing.
  if (!g_settings["wifi"].is<JsonObject>()) g_settings["wifi"].to<JsonObject>();
  g_settings["wifi"]["ssid"] = ssid;
  g_settings["wifi"]["password"] = password;
}

String settings_hostname() { return g_settings["hostname"] | ""; }

bool hostname_valid(const String &name) {
  size_t n = name.length();
  if (!n || n > 32 || name[0] == '-' || name[n - 1] == '-') return false;
  for (size_t i = 0; i < n; i++)
    if (!isalnum((uint8_t)name[i]) && name[i] != '-') return false;
  return true;
}

uint32_t settings_report_interval() {
  uint32_t v = g_settings["report_interval"] | 300u;
  if (v < 10) v = 10;
  if (v > 86400) v = 86400;
  return v;
}

#ifdef ZR_OTA_FEED
static const bool ANY_IMAGE = true;
#else
static const bool ANY_IMAGE = false;
#endif
bool settings_signed_only() { return !(g_settings["any_image"] | ANY_IMAGE); }
void settings_set_signed_only(bool on) {
  // Only what differs is kept, so another build starts the way it is meant to.
  if (on != ANY_IMAGE) g_settings.remove("any_image");
  else g_settings["any_image"] = !on;
}

bool settings_beta() { return g_settings["channel"] == "beta"; }
void settings_set_beta(bool on) {
  if (on) g_settings["channel"] = "beta";
  else g_settings.remove("channel");
}

// Both in one text of 48 hex digits.
bool settings_relay_key(RelayKey &out) {
  const char *s = g_settings["relay_key"] | "";
  if (strlen(s) != sizeof(out) * 2) return false;
  uint8_t *to = (uint8_t *)&out;
  for (size_t i = 0; i < sizeof(out); i++) {
    char two[3] = {s[i * 2], s[i * 2 + 1], 0};
    to[i] = strtoul(two, nullptr, 16);
  }
  return true;
}
bool settings_set_relay_key(const RelayKey *k) {
  if (k) {
    char s[sizeof(*k) * 2 + 1];
    for (size_t i = 0; i < sizeof(*k); i++) snprintf_P(s + i * 2, 3, PSTR("%02X"), ((const uint8_t *)k)[i]);
    g_settings["relay_key"] = s;
  } else g_settings.remove("relay_key");
  return settings_save();
}
bool settings_relay_on() { return !(g_settings["relay_off"] | false); }
void settings_set_relay_on(bool on) {
  if (on) g_settings.remove("relay_off");
  else g_settings["relay_off"] = true;
}

uint16_t settings_clear_foreign() {
  return clear_folder(LittleFS, "", [](const String &name) { return name == PATH + 1 || name == names_file() + 1; });
}

void settings_factory_reset() {
  zlog("boot", "erasing all settings");
  names_stop();
  LittleFS.end();
  LittleFS.format();
  // Tasmota's settings: its EEPROM sector and its rotating slots 0xF7-0xFD,
  // never a sector the running image uses.
  uint32_t first_free = (ESP.getSketchSize() + 0xFFF) / 0x1000;
  uint32_t eeprom = (ESP.getFlashChipRealSize() - 0x5000) / 0x1000;
  if (eeprom > first_free) ESP.flashEraseSector(eeprom);
  for (uint32_t sector = 0xF7; sector <= 0xFD; sector++)
    if (sector > first_free) ESP.flashEraseSector(sector);
  ESP.eraseConfig();
  g_settings.clear();
  g_settings.to<JsonObject>();
}
