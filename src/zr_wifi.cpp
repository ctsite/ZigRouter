// SPDX-License-Identifier: GPL-3.0-or-later
#include "zr_wifi.h"

#include <DNSServer.h>
#include <ESP8266WiFi.h>
#include <ESP8266WiFiGratuitous.h>
#include <ESP8266mDNS.h>

#include "zr_log.h"
#include "zr_settings.h"

static const uint32_t JOIN_TIMEOUT_MS = 45000;      // hotspot after this long without a connection
static const uint32_t HOTSPOT_AFTER_JOIN_MS = 300000;  // hotspot off this long after joining
static const uint32_t RETRY_MS = 60000;
static const uint32_t ANNOUNCE_MS = 60000;

static DNSServer dns;
static bool hotspot = false;
static bool mdns_up = false;
static uint32_t lost_since = 0;      // when the station link was last lost (or boot)
static uint32_t joined_at = 0;
static uint32_t last_begin = 0;
static uint32_t announced_at = 0;
static const char *last_error = "";
static String id, hostname, ap_ssid;
static WiFiEventHandler h_ip, h_disc;

String wifi_id() { return id; }
String wifi_hostname() { return hostname; }

static void take_hostname() {
  String set = settings_hostname();
  String lower = id;
  lower.toLowerCase();
  hostname = set.length() ? set : "zigrouter-" + lower;
  // Whoever is on the hotspot keeps it: a new name waits for its next start.
  if (!hotspot) ap_ssid = set.length() ? set : "ZigRouter-" + id;
}

void wifi_hostname_changed() {
  take_hostname();
  WiFi.hostname(hostname);  // renews the DHCP lease, which tells the router
  if (mdns_up) MDNS.setHostname(hostname);
  zlog("wifi", "hostname %s", hostname.c_str());
}

String wifi_hotspot_ssid() { return ap_ssid; }
bool wifi_connected() { return WiFi.status() == WL_CONNECTED; }
int8_t wifi_signal() { return wifi_connected() ? WiFi.RSSI() : 0; }
uint32_t wifi_address() { return wifi_connected() ? ntohl(WiFi.localIP().v4()) : 0; }
bool wifi_hotspot_on() { return hotspot; }
const char *wifi_last_error() { return last_error; }

static void start_hotspot() {
  if (hotspot) return;
  WiFi.mode(WIFI_AP_STA);
  WiFi.softAPConfig(IPAddress(192, 168, 4, 1), IPAddress(192, 168, 4, 1), IPAddress(255, 255, 255, 0));
  WiFi.softAP(ap_ssid.c_str());
  dns.setErrorReplyCode(DNSReplyCode::NoError);
  dns.start(53, "*", IPAddress(192, 168, 4, 1));
  hotspot = true;
  zlog("wifi", "hotspot %s on", ap_ssid.c_str());
}

static void stop_hotspot() {
  if (!hotspot) return;
  dns.stop();
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
  hotspot = false;
  take_hostname();
  zlog("wifi", "hotspot off");
}

static void begin_station() {
  String ssid = settings_wifi_ssid();
  if (!ssid.length()) return;
  String pass = settings_wifi_password();
  WiFi.begin(ssid.c_str(), pass.c_str());
  last_begin = millis();
  zlog("wifi", "joining \"%s\"", ssid.c_str());
}

void wifi_begin() {
  uint8_t mac[6];
  WiFi.macAddress(mac);
  char buf[8];
  snprintf(buf, sizeof(buf), "%02X%02X", mac[4], mac[5]);
  id = buf;
  take_hostname();

  WiFi.persistent(false);
  WiFi.setAutoReconnect(true);
  WiFi.hostname(hostname);
  WiFi.mode(WIFI_STA);
  // The SDK keeps this one in its own part of the flash, whatever persistent()
  // says: a slower mode chosen in Tasmota ("Wifi 2" or "Wifi 3") would stay.
  if (WiFi.getPhyMode() != WIFI_PHY_MODE_11N) {
    zlog("wifi", "802.11n again, was mode %u", (unsigned)WiFi.getPhyMode());
    WiFi.setPhyMode(WIFI_PHY_MODE_11N);
  }

  h_ip = WiFi.onStationModeGotIP([](const WiFiEventStationModeGotIP &e) {
    joined_at = millis();
    last_error = "";
    zlog("wifi", "connected, %s", e.ip.toString().c_str());
  });
  h_disc = WiFi.onStationModeDisconnected([](const WiFiEventStationModeDisconnected &e) {
    if (!lost_since) lost_since = millis();
    if (e.reason == WIFI_DISCONNECT_REASON_AUTH_FAIL || e.reason == WIFI_DISCONNECT_REASON_4WAY_HANDSHAKE_TIMEOUT ||
        e.reason == WIFI_DISCONNECT_REASON_HANDSHAKE_TIMEOUT)
      last_error = "wrong_password";
    else if (e.reason == WIFI_DISCONNECT_REASON_NO_AP_FOUND)
      last_error = "not_found";
    else
      last_error = "failed";
    static uint8_t last_reason = 0;
    if (e.reason != last_reason) zlog("wifi", "disconnected, reason %u", e.reason);
    last_reason = e.reason;
  });

  lost_since = millis();
  if (settings_wifi_ssid().length()) {
    begin_station();
  } else {
    zlog("wifi", "no network saved");
    start_hotspot();
  }
}

void wifi_join(const String &ssid, const String &password) {
  settings_set_wifi(ssid, password);
  settings_save();
  last_error = "";
  lost_since = millis();
  WiFi.disconnect(false);
  if (hotspot) WiFi.mode(WIFI_AP_STA);
  begin_station();
}

void wifi_loop() {
  if (hotspot) dns.processNextRequest();
  uint32_t now = millis();

  if (wifi_connected()) {
    lost_since = 0;
    if (!mdns_up) {
      mdns_up = MDNS.begin(hostname);
      if (mdns_up) MDNS.addService("http", "tcp", 80);
    }
    // Says on Wi-Fi whose this address is, as ESP-IDF does by itself: others keep
    // that for a few minutes only, and their question is a broadcast, which gets
    // lost more easily.
    if (now - announced_at >= ANNOUNCE_MS) {
      announced_at = now;
      experimental::ESP8266WiFiGratuitous::stationKeepAliveNow();
    }
    if (hotspot && joined_at && now - joined_at > HOTSPOT_AFTER_JOIN_MS && WiFi.softAPgetStationNum() == 0)
      stop_hotspot();
  } else {
    if (!lost_since) lost_since = now;
    if (!hotspot && now - lost_since > JOIN_TIMEOUT_MS) start_hotspot();
    // While the hotspot has a visitor, don't keep hopping channels to look for the network.
    if (settings_wifi_ssid().length() && now - last_begin > RETRY_MS &&
        !(hotspot && WiFi.softAPgetStationNum() > 0))
      begin_station();
  }
  if (mdns_up) MDNS.update();
}
