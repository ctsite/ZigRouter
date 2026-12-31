// SPDX-License-Identifier: GPL-3.0-or-later
// Wi-Fi: the home network from the settings, and an open hotspot with a
// captive portal whenever there is nothing to join or the join keeps
// failing. It is called ZigRouter-XXXX, or the hostname once one is set,
// stays up while joining (AP+STA) and goes off 5 minutes after the join
// succeeds.
#pragma once
#include <Arduino.h>

void wifi_begin();
void wifi_loop();

void wifi_join(const String &ssid, const String &password);  // save and join
bool wifi_connected();
bool wifi_hotspot_on();
String wifi_hotspot_ssid();
int8_t wifi_signal();          // dBm, 0 off the home network
uint32_t wifi_address();       // a.b.c.d as a << 24 | b << 16 | c << 8 | d, 0 off the home network
String wifi_hostname();        // the one from the settings, or zigrouter-xxxx
void wifi_hostname_changed();  // takes the one now in the settings
String wifi_id();  // last 4 hex digits of the station MAC, upper case
const char *wifi_last_error();  // "", "wrong_password", "not_found", "no_ip", "failed"
