// SPDX-License-Identifier: GPL-3.0-or-later
// ZigRouter: firmware for the Sonoff ZBBridge's ESP8266, which runs the
// EFR32's NCP firmware as a Zigbee router and gives it a web UI.
#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <sigma_delta.h>

#include "zr_efr32.h"
#include "zr_log.h"
#include "zr_map.h"
#include "zr_names.h"
#include "zr_ota.h"
#include "zr_relay.h"
#include "zr_settings.h"
#include "zr_tasmota.h"
#include "zr_web.h"
#include "zr_wifi.h"
#include "zr_zigbee.h"

static const uint8_t PIN_LED = 0;       // green, active low
static const uint8_t PIN_LED_LINK = 13; // blue, active low
static const uint8_t PIN_BUTTON = 16;   // pressed = low
static bool button_armed = false;       // only when the pin idles high at boot

static const char CLEARED[] = "cleared";  // in the settings, once Tasmota's files are gone

// First start after Tasmota, or after it ran here again: take its Wi-Fi so the
// device comes back on the same network. Its settings in the flash stay for the
// way back, so their checksum tells the next time.
static void migrate_from_tasmota() {
  static const char MARK[] = "tasmota";
  const bool have = settings_wifi_ssid().length(), marked = g_settings[MARK].is<uint32_t>();
  TasmotaWifi t;
  uint32_t where = tasmota_read_wifi(&t);
  if (!where) {
    if (!have) zlog("boot", "no Tasmota settings found");
    if (marked) return;
    g_settings[MARK] = 0;
    settings_save();
    return;
  }
  const uint32_t mark = g_settings[MARK] | 0u;
  if (!tasmota_ran(have, marked, mark, t.crc)) {
    if (!marked) {
      g_settings[MARK] = t.crc;
      settings_save();
    }
    memset(&t, 0, sizeof(t));
    return;
  }
  if (have) zlog("boot", "Tasmota ran here again");
  g_settings.remove(CLEARED);
  g_settings[MARK] = t.crc;
  int i = t.ssid[0][0] ? 0 : 1;
  settings_set_wifi(t.ssid[i], t.password[i]);
  if (settings_wifi_ssid() != t.ssid[i]) zlog("boot", "Wi-Fi from Tasmota could not be stored");
  char from[24];
  snprintf(from, sizeof(from), "tasmota@%06X", (unsigned)where);
  g_settings["migrated_from"] = from;
  settings_save();
  zlog("boot", "Wi-Fi \"%s\" taken from Tasmota %u.%u.%u settings at 0x%06X", t.ssid[i],
       (unsigned)(t.version >> 24), (unsigned)((t.version >> 16) & 0xFF), (unsigned)((t.version >> 8) & 0xFF),
       (unsigned)where);
  memset(&t, 0, sizeof(t));
}

// Once after Tasmota, and once on a device whose earlier version left the files
// there. Not during the start: whatever went wrong here would then do so at
// every start, before the page or the hotspot are there. So it waits for those,
// and is noted as done before it begins.
static void tasmota_files_loop() {
  static bool done = false;
  if (done || names_busy() || !(wifi_connected() || wifi_hotspot_on())) return;
  done = true;
  if (g_settings[CLEARED] | false) return;
  g_settings[CLEARED] = true;
  const bool saved = settings_save();
  uint16_t gone = settings_clear_foreign();
  if (gone) zlog("boot", "%u files of Tasmota's removed", gone);
  if (gone || !saved) settings_save();  // they may have left no room for it
}

enum class Blue : uint8_t { Off, Dim, Full };
static const uint8_t DIM_PERCENT = 40;  // of the time lit; looks like about two thirds

// The chip dims the pin by itself, so neither the radio link's timing nor a
// loop that is busy for seconds shows in the light.
static void blue_led(Blue want) {
  static Blue now = Blue::Off;
  if (want == now) return;
  now = want;
  if (want == Blue::Dim) {
    sigmaDeltaSetup(0, 1220);  // its slowest, still too fast to see
    sigmaDeltaWrite(0, 255 - 255 * DIM_PERCENT / 100);  // the share of time high, that is dark
    sigmaDeltaAttachPin(PIN_LED_LINK, 0);
  } else {
    digitalWrite(PIN_LED_LINK, want == Blue::Full ? LOW : HIGH);
    sigmaDeltaDetachPin(PIN_LED_LINK);
  }
}

static void leds_loop() {
  static uint32_t last = 0;
  uint32_t now = millis();
  if (now - last < 50) return;
  last = now;
  // Green: dark while all is quiet, lit while messages pass or a ping runs.
  // Off the home network it shows that instead: blinking slowly while the
  // hotspot is up, fast while connecting.
  bool on, traffic = zigbee_active() || bridge_busy();
  if (wifi_connected()) on = traffic;
  else if (wifi_hotspot_on()) on = (now / 500) % 2;
  else on = (now / 125) % 2;
  digitalWrite(PIN_LED, on ? LOW : HIGH);
  // Blue: on whenever there is power, a little darker once on Wi-Fi. It blinks
  // while messages pass, and slowly while joining or leaving a Zigbee network.
  bool dark = traffic ? (now / 100) % 2 : zigbee_busy() && (now / 250) % 2;
  blue_led(dark ? Blue::Off : wifi_connected() ? Blue::Dim : Blue::Full);
}

// Holding the button for 10 seconds erases every setting.
static void button_loop() {
  static uint32_t down_since = 0;
  static bool fired = false;
  if (!button_armed) return;
  bool down = digitalRead(PIN_BUTTON) == LOW;
  uint32_t now = millis();
  if (!down) {
    down_since = 0;
    fired = false;
    return;
  }
  if (!down_since) {
    down_since = now ? now : 1;
    zlog("boot", "button pressed");
  }
  if (!fired && now - down_since >= 10000) {
    fired = true;
    settings_factory_reset();
    web_restart_soon();
  }
}

void setup() {
  efr32_begin();  // first: pins high before anything else can glitch them
  digitalWrite(PIN_LED, HIGH);
  pinMode(PIN_LED, OUTPUT);
  digitalWrite(PIN_LED_LINK, HIGH);
  pinMode(PIN_LED_LINK, OUTPUT);
  blue_led(Blue::Full);

  zlog("boot", "ZigRouter %s (%s), reset reason: %s", ZR_VERSION, ZR_BUILD, ESP.getResetReason().c_str());
  uint32_t why = ESP.getResetInfoPtr()->reason;
  if (why == REASON_EXCEPTION_RST || why == REASON_SOFT_WDT_RST) zlog("boot", "%s", ESP.getResetInfo().c_str());
  pinMode(PIN_BUTTON, INPUT);
  button_armed = digitalRead(PIN_BUTTON) == HIGH;
  if (button_armed) zlog("boot", "button idles high: hold 10 s to erase settings");
  else zlog("boot", "button idles low: hold-to-erase off");
  if (settings_begin()) zlog("boot", "settings loaded");
  else zlog("boot", "no settings yet");
  migrate_from_tasmota();
  names_begin();
  relay_begin();
  wifi_begin();
  web_begin();
  zigbee_begin();
}

void loop() {
  wifi_loop();
  web_loop();
  efr32_loop();
  zigbee_loop();
  relay_loop();
  map_loop();
  names_loop();
  ota_loop();
  leds_loop();
  button_loop();
  tasmota_files_loop();
  delay(1);  // lets the processor rest until something happens
}
