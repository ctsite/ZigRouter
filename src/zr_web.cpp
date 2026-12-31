// SPDX-License-Identifier: GPL-3.0-or-later
#include "zr_web.h"

#include <ESP8266WebServer.h>
#include <ESP8266WiFi.h>
#include <StreamDev.h>

#include "web_page.h"
#include "zr_efr32.h"
#include "zr_ezsp.h"
#include "zr_log.h"
#include "zr_map.h"
#include "zr_names.h"
#include "zr_origin.h"
#include "zr_ota.h"
#include "zr_relay.h"
#include "zr_settings.h"
#include "zr_upload.h"
#include "zr_wifi.h"
#include "zr_zigbee.h"

extern "C" {
#include <user_interface.h>
}

static ESP8266WebServer server(80);
static uint32_t restart_at = 0;

static const char JSON[] PROGMEM = "application/json", TEXT[] PROGMEM = "text/plain; charset=utf-8";

// The head of an answer whose content follows in pieces of size bytes in all.
static void send_head(int code, PGM_P type, size_t size) {
  server.sendHeader(F("Cache-Control"), F("no-store"));
  server.setContentLength(size);
  server.send(code, type, emptyString);
}

// The library gives up after a second in which nothing could be sent. A lost
// packet takes longer than that to be sent again, and the page arrived cut off.
// Whoever is gone for good is dropped, so that the parts still to come don't
// wait as well. The serial bridge stands still meanwhile, so with it on the
// library's second has to do.
static void send_part(PGM_P text, size_t size) {
  WiFiClient &to = server.client();
  StreamConstPtr part(text, size);
  part.setTimeout(bridge_active() ? 1000 : 5000);
  size_t sent = 0;
  if ((size_t)to.availableForWrite() >= size) sent = part.sendSize(to, size);
  else ezsp_serve_during([&]() { sent = part.sendSize(to, size); });
  if (sent < size) to.abort();
}

// Passes what is written on in pieces of one TCP segment, so that an answer
// never needs to be in memory as a whole.
class Pieces : public Print {
 public:
  using Print::write;
  ~Pieces() { flush(); }
  size_t write(uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t *p, size_t n) override {
    for (size_t i = 0; i < n; i++) {
      buf[len++] = p[i];
      if (len == sizeof(buf)) flush();
    }
    return n;
  }
  void flush() override {
    if (len) send_part(buf, len);
    len = 0;
  }

 private:
  char buf[536];
  size_t len = 0;
};

// Finds out how long an answer in pieces will be.
class Counter : public Print {
 public:
  using Print::write;
  size_t write(uint8_t) override { return ++total, 1; }
  size_t write(const uint8_t *, size_t n) override {
    total += n;
    return n;
  }
  size_t total = 0;
};

static void send_json(int code, JsonDocument &doc) {
  send_head(code, JSON, measureJson(doc));
  Pieces out;
  serializeJson(doc, out);
}

static void send_ok() {
  send_head(200, JSON, 11);
  send_part(PSTR("{\"ok\":true}"), 11);
}

static void send_error(int code, const char *error) {
  char text[48];  // no document: a refusal has to work when memory is short
  size_t n = snprintf_P(text, sizeof(text), PSTR("{\"error\":\"%s\"}"), error);
  send_head(code, JSON, n);
  send_part(text, n);
}

static bool read_body(JsonDocument &doc) {
  if (!server.hasArg("plain")) return false;
  return !deserializeJson(doc, server.arg("plain")) && doc.is<JsonObject>();
}

static bool captive_redirect() {
  // In the hotspot, every other host name lands on the page.
  if (!wifi_hotspot_on()) return false;
  String host = server.hostHeader();
  if (host == F("192.168.4.1") || host.equalsIgnoreCase(wifi_hostname()) || host.equalsIgnoreCase(wifi_hostname() + F(".local")))
    return false;
  if (WiFi.localIP().isSet() && host == WiFi.localIP().toString()) return false;
  server.sendHeader(F("Location"), F("http://192.168.4.1/"), true);
  server.send(302, TEXT, emptyString);
  return true;
}

static void handle_page() {
  if (captive_redirect()) return;
  // The browser asks each time, but gets the page only when it has changed.
  server.sendHeader(F("Cache-Control"), F("no-cache"));
  server.sendHeader(F("ETag"), FPSTR(WEB_PAGE_ETAG));
  if (server.header(F("If-None-Match")).indexOf(FPSTR(WEB_PAGE_ETAG)) >= 0) {
    server.setContentLength(WEB_PAGE_GZ_LEN);  // of the page it stands for: nothing follows
    server.send(304, PSTR("text/html; charset=utf-8"), emptyString);
    return;
  }
  server.sendHeader(F("Content-Encoding"), F("gzip"));
  server.setContentLength(WEB_PAGE_GZ_LEN);
  server.send(200, PSTR("text/html; charset=utf-8"), emptyString);
  send_part((PGM_P)WEB_PAGE_GZ, WEB_PAGE_GZ_LEN);
}

// The library empties a header by its length alone: the characters of the
// request before are still there, so only the length tells that there is none.
static bool from_own_page() {
  const String &origin = server.header(F("Origin"));
  return !origin.length() || own_origin(origin.c_str(), server.hostHeader().c_str());
}

// Which way the one who asks came in.
static const char *asked_over() { return server.client().localIP() == WiFi.softAPIP() ? "hotspot" : "home"; }

static void handle_status() {
  if (ota_busy()) {
    char text[128];
    ota_progress(text, sizeof(text));
    send_head(200, JSON, strlen(text));
    send_part(text, strlen(text));
    return ota_told();
  }
  JsonDocument d;
  d["id"] = wifi_id();
  d["version"] = ZR_VERSION;
  d["build"] = ZR_BUILD;
  d["official"] = (bool)ZR_OFFICIAL;
  d["signed_only"] = settings_signed_only();
  d["core"] = ESP.getCoreVersion();
  d["sdk"] = ESP.getSdkVersion();
  d["chip"] = "ESP8266EX";
  d["cpu_mhz"] = ESP.getCpuFreqMHz();
  char hex[12];
  snprintf(hex, sizeof(hex), "%06X", ESP.getFlashChipId());
  d["flash_id"] = hex;
  d["flash"] = ESP.getFlashChipRealSize();
  d["sketch"] = ESP.getSketchSize();
  d["sketch_free"] = ESP.getFreeSketchSpace();
  d["heap"] = ESP.getFreeHeap();
  d["heap_max_block"] = ESP.getMaxFreeBlockSize();
  d["heap_frag"] = ESP.getHeapFragmentation();
  d["uptime"] = (uint32_t)(micros64() / 1000000);  // millis() wraps after 49 days
  d["reset_reason"] = ESP.getResetReason();
  d["lang"] = g_settings["lang"] | "";
  d["report_interval"] = settings_report_interval();
  d["migrated"] = g_settings["migrated_from"] | "";

  JsonObject w = d["wifi"].to<JsonObject>();
  w["connected"] = wifi_connected();
  w["ssid"] = settings_wifi_ssid();
  w["rssi"] = wifi_connected() ? WiFi.RSSI() : 0;
  w["channel"] = WiFi.channel();
  w["ip"] = wifi_connected() ? WiFi.localIP().toString() : String();
  w["gateway"] = wifi_connected() ? WiFi.gatewayIP().toString() : String();
  w["mac"] = WiFi.macAddress();
  w["hostname"] = wifi_hostname();
  w["hotspot"] = wifi_hotspot_on();
  w["hotspot_ssid"] = wifi_hotspot_ssid();
  w["error"] = wifi_last_error();
  w["via"] = asked_over();

  JsonObject z = d["efr32"].to<JsonObject>();
  z["mode"] = efr32_mode_name();
  z["rx_bytes"] = efr32_rx_bytes();
  z["tx_bytes"] = efr32_tx_bytes();
  JsonObject b = z["bridge"].to<JsonObject>();
  b["on"] = bridge_active();
  b["port"] = bridge_port();
  b["client"] = bridge_client();
  zigbee_status(d["zigbee"].to<JsonObject>());
  ota_status(d["update"].to<JsonObject>());
  names_status(d["names"].to<JsonObject>());
  relay_status(d["relay"].to<JsonObject>());
  send_json(200, d);
  ota_told();
}

// For the family's home page, which asks every address at home who is there.
// Any page may read this answer and no other, so it says no more than what
// stands here. A hostname has only letters, digits and hyphens.
static void handle_reach() {
  char text[160];
  int size = snprintf_P(text, sizeof(text), PSTR("{\"via\":\"%s\",\"product\":\"ZigRouter\",\"name\":\"%s\",\"version\":\"%s\"}"), asked_over(),
                        wifi_hostname().c_str(), ZR_VERSION);
  server.sendHeader(F("Access-Control-Allow-Origin"), F("*"));
  send_head(200, JSON, size);
  send_part(text, size);
}

static void handle_zigbee() {
  JsonDocument body;
  if (!read_body(body)) return send_error(400, "bad_request");
  String action = body["action"] | "";
  bool ok;
  if (action == "join" && body["index"].is<uint8_t>()) ok = zigbee_join_found(body["index"]);
  else if (action == "join") ok = zigbee_join();
  else if (action == "leave") ok = zigbee_leave();
  else if (action == "ping") ok = zigbee_ping();
  else if (action == "report") {
    ok = zigbee_online();
    zigbee_report_soon();
  } else return send_error(400, "bad_request");
  if (!ok) return send_error(409, "not_now");
  send_ok();
}

static void handle_map_start() {
  if (ota_busy()) return send_error(409, "busy");  // a check needs the memory, for a second or two
  if (!map_start()) return send_error(409, "not_now");
  send_ok();
}

// Written by hand in pieces: a big mesh would not fit the heap as one document.
static void write_map(Print &out, uint32_t age) {
  const MapNode *n;
  const MapLink *l;
  uint8_t nodes = map_nodes(n);
  uint16_t links = map_links(l);
  char item[64];
  out.printf_P(PSTR("{\"state\":\"%s\",\"age\":%u,\"nodes\":["), map_state(), (unsigned)age);
  for (uint8_t i = 0; i < nodes; i++) {
    int k = snprintf_P(item, sizeof(item), PSTR("%s[%u,%u,%u,\""), i ? "," : "", n[i].node, n[i].type, n[i].ask);
    for (int j = 7; j >= 0; j--) k += snprintf_P(item + k, sizeof(item) - k, PSTR("%02x"), n[i].eui[j]);
    out.write(item, k);
    out.print(F("\"]"));
  }
  out.print(F("],\"links\":["));
  for (uint16_t i = 0; i < links; i++)
    out.write(item, snprintf_P(item, sizeof(item), PSTR("%s[%u,%u,%u]"), i ? "," : "", l[i].from, l[i].to, l[i].lqi));
  out.print(F("]}"));
}
static void handle_map() {
  uint32_t age = map_age();  // read once: another digit would change the length
  Counter all;
  write_map(all, age);
  send_head(200, JSON, all.total);
  Pieces out;
  write_map(out, age);
}

static void handle_names() {
  char head[40];
  size_t n = snprintf_P(head, sizeof(head), PSTR("{\"rev\":%u,\"names\":["), (unsigned)names_rev());
  send_head(200, JSON, n + names_size() + 2);
  send_part(head, n);
  names_send(send_part);
  send_part(PSTR("]}"), 2);
}

static void handle_names_change() {
  JsonDocument body;
  if (!read_body(body)) return send_error(400, "bad_request");
  String action = body["action"] | "";
  const char *why = "";
  if (action == "read") why = names_read(body["host"] | "", body["password"] | "");
  else if (action == "read_one" && body["node"].is<uint16_t>()) why = names_read_one(body["node"]);
  else if (action == "forget") why = names_forget() ? "" : "save_failed";
  else return send_error(400, "bad_request");
  if (*why) return send_error(409, why);
  send_ok();
}

static void handle_scan() {
  int n = WiFi.scanComplete();
  JsonDocument d;
  if (n == WIFI_SCAN_FAILED || (n < 0 && n != WIFI_SCAN_RUNNING)) {
    WiFi.scanNetworks(true, false);
    d["scanning"] = true;
  } else if (n == WIFI_SCAN_RUNNING) {
    d["scanning"] = true;
  } else {
    d["scanning"] = false;
    JsonArray a = d["networks"].to<JsonArray>();
    for (int i = 0; i < n; i++) {
      if (!WiFi.SSID(i).length()) continue;
      JsonObject o = a.add<JsonObject>();
      o["ssid"] = WiFi.SSID(i);
      o["rssi"] = WiFi.RSSI(i);
      o["secure"] = WiFi.encryptionType(i) != ENC_TYPE_NONE;
      o["channel"] = WiFi.channel(i);
    }
    WiFi.scanDelete();
  }
  send_json(200, d);
}

static void handle_wifi() {
  JsonDocument body;
  if (!read_body(body)) return send_error(400, "bad_request");
  String ssid = body["ssid"] | "";
  String pass = body["password"] | "";
  if (!ssid.length() || ssid.length() > 32 || pass.length() > 64) return send_error(400, "bad_request");
  send_ok();
  wifi_join(ssid, pass);
}

static void handle_settings() {
  JsonDocument body;
  bool renamed = false, switched = false;
  if (!read_body(body)) return send_error(400, "bad_request");
  if (body["channel"].is<const char *>()) {
    bool beta = body["channel"] == "beta";
    if ((!beta && body["channel"] != "stable") || !ota_has_beta()) return send_error(400, "bad_request");
    switched = beta != settings_beta();
    if (switched && !ota_forget()) return send_error(409, "busy");
    settings_set_beta(beta);
  }
  if (body["signed_only"].is<bool>()) {
    bool on = body["signed_only"];
    // A page of another site can send this only as some other type without the
    // browser asking here first, and it must not switch the check off.
    if (!on && !server.header(F("Content-Type")).startsWith(F("application/json"))) return send_error(403, "not_json");
    if (on != settings_signed_only()) zlog("ota", "official versions only: %s", on ? "on" : "off");
    settings_set_signed_only(on);
  }
  if (body["relay"].is<bool>()) settings_set_relay_on(body["relay"]);
  if (body["lang"].is<const char *>()) {
    String lang = body["lang"].as<String>();
    if (lang.length() > 15) return send_error(400, "bad_request");
    g_settings["lang"] = lang;
  }
  if (body["hostname"].is<const char *>()) {
    String name = body["hostname"].as<String>();
    if (name.length() && !hostname_valid(name)) return send_error(400, "bad_hostname");
    renamed = name != settings_hostname();
    g_settings["hostname"] = name;
  }
  if (body["report_interval"].is<uint32_t>()) {
    uint32_t v = body["report_interval"];
    if (v < 10 || v > 86400) return send_error(400, "bad_request");
    if (v != settings_report_interval()) zigbee_report_soon();
    g_settings["report_interval"] = v;
  }
  if (!settings_save()) return send_error(500, "save_failed");
  send_ok();
  if (switched) ota_check();  // whoever chooses a channel wants to know what it has
  if (renamed) {
    wifi_hostname_changed();
    zigbee_report_soon();
  }
}

static void handle_efr32() {
  JsonDocument body;
  if (!read_body(body)) return send_error(400, "bad_request");
  String action = body["action"] | "";
  if (action == "reset") efr32_reset();
  else if (action == "bootloader") efr32_enter_bootloader();
  else if (action == "hold") efr32_hold(true);
  else if (action == "press") efr32_press(constrain((uint32_t)(body["ms"] | 5000), (uint32_t)100, (uint32_t)10000));
  else if (action == "bridge_on") bridge_start(body["port"] | 8888);
  else if (action == "bridge_off") bridge_stop();
  else return send_error(400, "bad_request");
  JsonDocument d;
  d["ok"] = true;
  d["mode"] = efr32_mode_name();
  send_json(200, d);
}

static void handle_update() {
  JsonDocument body;
  if (!read_body(body)) return send_error(400, "bad_request");
  String action = body["action"] | "";
  const char *why = "";
  if (action == "check") why = ota_check() ? "" : "busy";
  else if (action == "install") why = ota_install(body["version"] | "");
  else return send_error(400, "bad_request");
  if (*why) return send_error(409, why);
  send_ok();
}

static void handle_log() {
  ZlogText text = zlog_text();
  send_head(200, TEXT, text.first_len + text.rest_len);
  if (text.first_len) send_part(text.first, text.first_len);
  if (text.rest_len) send_part(text.rest, text.rest_len);
}

static void handle_factory_reset() {
  send_ok();
  settings_factory_reset();
  restart_at = millis() + 500;
}

static void handle_restart() {
  send_ok();
  zlog("boot", "restart requested");
  restart_at = millis() + 500;
}

static void handle_upload_chunk() {
  HTTPUpload &up = server.upload();
  if (up.status == UPLOAD_FILE_START) {
    zlog("ota", "upload %s", up.filename.c_str());
    upload_start();
  } else if (up.status == UPLOAD_FILE_WRITE) {
    upload_data(up.buf, up.currentSize);
  } else if (up.status == UPLOAD_FILE_END) {
    upload_end();
  } else if (up.status == UPLOAD_FILE_ABORTED) {
    upload_aborted();
  }
}

static void handle_upload_done() {
  // A request without a file gets here too, and must not restart anything.
  const char *why = upload_error();
  if (*why) {
    upload_start();
    zlog("ota", "upload refused: %s", why);
    return send_error(400, why);
  }
  JsonDocument d;
  d["ok"] = true;
  d["size"] = upload_size();
  send_json(200, d);
  restart_at = millis() + 1000;
}

static void handle_not_found() {
  if (captive_redirect()) return;
  server.send_P(404, TEXT, PSTR("Not found"));
}

// The addresses, in flash. The library's own list costs over 100 bytes of heap
// for each of them.
struct Route {
  char path[24];
  HTTPMethod method;
  bool always;  // also while an update downloads, when memory is short
  void (*handler)();
};
static const Route ROUTES[] PROGMEM = {
    {"/", HTTP_GET, true, handle_page},
    {"/api/status", HTTP_GET, true, handle_status},
    {"/api/reach", HTTP_GET, false, handle_reach},
    {"/api/wifi/scan", HTTP_GET, false, handle_scan},
    {"/api/wifi", HTTP_POST, false, handle_wifi},
    {"/api/settings", HTTP_POST, false, handle_settings},
    {"/api/efr32", HTTP_POST, false, handle_efr32},
    {"/api/zigbee", HTTP_POST, false, handle_zigbee},
    {"/api/map", HTTP_GET, false, handle_map},
    {"/api/map", HTTP_POST, false, handle_map_start},
    {"/api/names", HTTP_GET, false, handle_names},
    {"/api/names", HTTP_POST, false, handle_names_change},
    {"/api/update", HTTP_POST, true, handle_update},
    {"/api/log", HTTP_GET, false, handle_log},
    {"/api/restart", HTTP_POST, false, handle_restart},
    {"/api/factory-reset", HTTP_POST, false, handle_factory_reset},
    {"/api/firmware", HTTP_POST, true, handle_upload_done},
    // Captive portal probes.
    {"/generate_204", HTTP_GET, true, handle_page},
    {"/hotspot-detect.html", HTTP_GET, true, handle_page},
};

class Router : public ESP8266WebServer::RequestHandlerType {
 public:
  bool canHandle(HTTPMethod method, const String &uri) override {
    for (const Route &one : ROUTES) {
      memcpy_P(&route, &one, sizeof(route));
      if (route.method == method && uri == route.path) return true;
    }
    return false;
  }
  // Asked before a file's first byte is taken, so another page's file never
  // gets as far as the flash.
  bool canUpload(const String &) override { return route.handler == handle_upload_done && from_own_page(); }
  void upload(ESP8266WebServer &, const String &, HTTPUpload &) override { handle_upload_chunk(); }
  bool handle(ESP8266WebServer &, HTTPMethod method, const String &uri) override {
    if (!canHandle(method, uri)) return false;
    if (method != HTTP_GET && !from_own_page()) {
      zlog("web", "refused %s, asked by another page", uri.c_str());
      send_error(403, "other_page");
      return true;
    }
    ezsp_serve(false);  // a handler may use the link itself
    if (route.always || !ota_installing()) route.handler();
    else send_error(503, "updating");
    ezsp_serve(true);
    return true;
  }

 private:
  Route route;  // the one that fits the request
};
static Router router;

void web_begin() {
  server.collectHeaders("Content-Type", "Origin");  // beside those the library keeps anyway
  server.addHandler(&router);
  server.onNotFound(handle_not_found);
  server.begin();
}

void web_restart_soon() { restart_at = millis() + 500; }
bool web_restarting() { return restart_at; }

// The networks found stay in memory until the page asks for them, which it
// never does once it is closed.
static void drop_old_scan() {
  static uint32_t done_at = 0;
  static bool done = false;
  bool now_done = WiFi.scanComplete() >= 0;
  if (now_done && !done) done_at = millis();
  done = now_done;
  if (done && millis() - done_at > 30000) WiFi.scanDelete();
}

void web_loop() {
  // Half a request, or an upload, holds this up for seconds.
  ezsp_serve(true);
  server.handleClient();
  ezsp_serve(false);
  drop_old_scan();
  if (restart_at && (int32_t)(millis() - restart_at) >= 0) {
    zlog("boot", "restarting");
    delay(100);
    // Tells the access point, which may otherwise still take it for connected
    // when it comes back.
    WiFi.disconnect(false);
    delay(100);
    ESP.restart();
  }
}
