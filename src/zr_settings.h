// SPDX-License-Identifier: GPL-3.0-or-later
// Settings are one JSON document in LittleFS (/settings.json). The parsed
// tree is edited and written back whole, so keys this version doesn't
// know survive a save; keys are only ever added, never repurposed.
#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>

extern JsonDocument g_settings;

bool settings_begin();  // mounts the file system and loads; false when there was no valid file
bool settings_save();

String settings_wifi_ssid();
String settings_wifi_password();
void settings_set_wifi(const String &ssid, const String &password);

String settings_hostname();  // "" when none was chosen
// Letters, digits and hyphens, no hyphen at either end, at most 32.
bool hostname_valid(const String &name);

uint32_t settings_report_interval();  // seconds

// Whether only firmware the project signed is installed. A build with an update
// server of its own (ZR_OTA_FEED) starts with it off.
bool settings_signed_only();
void settings_set_signed_only(bool on);

// Whether it is offered betas, too.
bool settings_beta();
void settings_set_beta(bool on);

// What a bridge handed over for the Wi-Fi link (zr_relay), and the network it
// did so in.
struct RelayKey {
  uint8_t key[16], network[8];
};
bool settings_relay_key(RelayKey &out);           // false when there is none
bool settings_set_relay_key(const RelayKey *k);  // saves; none forgets it
bool settings_relay_on();
void settings_set_relay_on(bool on);

// Removes every file but this firmware's own, folders included: Tasmota's file
// system lies where ours does, so its files are still there after the switch.
// Returns how many went.
uint16_t settings_clear_foreign();

// Erases every setting: the file system, the SDK's own Wi-Fi config, and
// the settings Tasmota left behind (or the next start would bring its
// Wi-Fi back). The caller restarts afterwards.
void settings_factory_reset();
