// SPDX-License-Identifier: GPL-3.0-or-later
#include "zr_names.h"

#include <ESP8266WiFi.h>
#include <LittleFS.h>
#include <base64.h>
#include <time.h>

#include <memory>
#include <new>

#include "zr_efr32.h"
#include "zr_ezsp.h"
#include "zr_log.h"
#include "zr_ota.h"
#include "zr_settings.h"
#include "zr_wifi.h"
#include "zr_zigbee.h"

static const char PATH[] = "/names.json", TMP[] = "/names.tmp";
static const uint8_t MOST = 99;               // Tasmota takes no higher number
static const uint32_t CONNECT_MS = 3000, QUIET_MS = 8000;
static const uint32_t GAP_MS = 150;           // between questions, for the coordinator to do its own work
static const time_t CLOCK_SET = 1797811200;   // 2026-12-21; an unset clock says 1970

enum class Ask : uint8_t {
  All,     // ZbStatus1: every name in one answer
  Number,  // ZbStatus2 <number>: the devices a cut off list left out
  Node,    // ZbStatus2 0x1234: a single one
};
struct Walk {
  WiFiClient client;
  File out;
  IPAddress ip;
  String host, password;
  NameReader reader;
  Ask ask = Ask::All;
  bool asked = false, in_body = false, got = false;
  uint8_t tries = 0;
  uint8_t count = 0, named = 0;
  uint8_t known = 0;       // those this router hears itself
  uint16_t node = 0;
  int http = 0;
  uint32_t at = 0;         // when it was asked, last heard, or failed
  char line[16];           // the start of a header line
  uint8_t line_len = 0;
};
static std::unique_ptr<Walk> walk;
static const char *error = "";
static String tried;       // the address the error is about
static int32_t error_node = -1;
static uint64_t read_at = 0;  // since the start; 0: not read since then

static const char *stored(const char *key) { return g_settings["names"][key] | ""; }

static int32_t age() {
  if (read_at) return (micros64() - read_at) / 1000000;
  time_t at = g_settings["names"]["at"] | 0, now = time(nullptr);
  return at && now > at ? now - at : -1;
}

static void drop() {
  if (!walk) return;
  walk->client.stop();
  if (walk->out) walk->out.close();
  walk.reset();
  LittleFS.remove(TMP);
}

static void fail(const char *why) {
  zlog("names", "reading from %s failed: %s", walk->host.c_str(), why);
  error = why;
  tried = walk->host;
  error_node = walk->ask == Ask::Node ? walk->node : -1;
  drop();
}

static const char *start(const char *host, const char *password) {
  if (walk || ota_busy()) return "busy";
  if (!efr32_uart_free()) return "in_use";  // connecting may stop the bridge for seconds
  if (!wifi_connected()) return "no_wifi";
  IPAddress ip;
  if (!ip.fromString(host) || !ip.isV4() || !ip.isSet()) return "bad_address";
  if (ip == WiFi.localIP()) return "not_tasmota";  // this very web server, busy with this request
  if (ESP.getFreeHeap() < 12000) return "no_memory";
  walk.reset(new (std::nothrow) Walk);
  if (!walk) return "no_memory";
  walk->ip = ip;
  walk->host = ip.toString();
  walk->password = password;
  walk->out = LittleFS.open(TMP, "w");
  if (!walk->out) {
    drop();
    return "save_failed";
  }
  error = "";
  error_node = -1;
  return "";
}

static void question() {
  Walk &w = *walk;
  w.reader.reset();
  w.http = 0;
  w.in_body = w.got = false;
  w.line_len = 0;
  w.client.setTimeout(CONNECT_MS);
  bool up = false;
  ezsp_serve_during([&]() { up = w.client.connect(w.ip, 80); });
  w.at = millis();
  w.asked = up;
  if (!up) return;
  char command[24];
  if (w.ask == Ask::All) strcpy(command, "ZbStatus1");
  else if (w.ask == Ask::Number) snprintf(command, sizeof(command), "ZbStatus2%%20%u", w.count + 1);
  else snprintf(command, sizeof(command), "ZbStatus2%%200x%04X", w.node);
  // Tasmota ignores commands that don't come from its own pages, so this says
  // so. HTTP/1.0 keeps the answer in one piece.
  String q = String(F("GET /cm?cmnd=")) + command + F(" HTTP/1.0\r\nHost: ") + w.host + F("\r\nReferer: http://") + w.host +
             F("/\r\nUser-Agent: ZigRouter\r\n");
  if (w.password.length()) q += String(F("Authorization: Basic ")) + base64::encode("admin:" + w.password, false) + F("\r\n");
  q += F("Connection: close\r\n\r\n");
  w.client.write(q.c_str(), q.length());
}

static bool heard_here(uint16_t node) {
  const ZbNeighbor *nb;
  uint8_t n = zigbee_neighbors(nb);
  for (uint8_t i = 0; i < n; i++)
    if (nb[i].node == node) return true;
  const ZbChild *ch;
  n = zigbee_children(ch);
  for (uint8_t i = 0; i < n; i++)
    if (ch[i].node == node) return true;
  return false;
}

// One device per line, each with a comma before it.
static bool write_line(const NamedDevice &v) {
  JsonDocument d;
  d.add(v.node);
  d.add((const char *)v.name);
  d.add((const char *)v.model);
  File &f = walk->out;
  return f.print(',') && serializeJson(d, f) && f.print('\n');
}

// The other names stay as they are; this one goes last.
static bool copy_others(uint16_t but) {
  File f = LittleFS.open(PATH, "r");
  while (f && f.available()) {
    String line = f.readStringUntil('\n');
    if (line.length() < 3 || strtoul(line.c_str() + 2, nullptr, 10) == but) continue;
    walk->count++;
    if (strncmp(strchr(line.c_str() + 2, ',') ?: "", ",\"\"", 3)) walk->named++;
    if (!walk->out.print(line) || !walk->out.print('\n')) return false;
  }
  return true;
}

static void finish() {
  Walk &w = *walk;
  w.out.close();
  LittleFS.remove(PATH);
  if (!LittleFS.rename(TMP, PATH)) return fail("save_failed");
  if (!g_settings["names"].is<JsonObject>()) g_settings["names"].to<JsonObject>();
  if (w.ask != Ask::Node) {
    time_t now = time(nullptr);
    const ZbNeighbor *nb;
    g_settings["names"]["host"] = w.host;
    g_settings["names"]["password"] = w.password;
    g_settings["names"]["at"] = now > CLOCK_SET ? (uint32_t)now : 0;
    // Not one of the routers heard here is on the list: another network's coordinator.
    g_settings["names"]["other"] = zigbee_online() && zigbee_neighbors(nb) >= 4 && !w.known;
    read_at = micros64();
  }
  g_settings["names"]["count"] = w.count;
  g_settings["names"]["named"] = w.named;
  g_settings["names"]["rev"] = names_rev() + 1;
  if (!settings_save()) return fail("save_failed");
  if (w.ask == Ask::Node) zlog("names", "0x%04X read from %s", w.node, w.host.c_str());
  else zlog("names", "%u devices read from %s, %u with a name", w.count, w.host.c_str(), w.named);
  drop();
}

static void keep(const NamedDevice &v) {
  Walk &w = *walk;
  w.got = true;
  if (w.ask == Ask::Node && !copy_others(v.node)) return fail("save_failed");
  if (!write_line(v)) return fail("save_failed");
  w.count++;
  if (v.name[0]) w.named++;
  if (heard_here(v.node)) w.known++;
}

// The connection is over: what did it bring?
static void judge() {
  Walk &w = *walk;
  w.client.stop();
  w.asked = false;
  w.at = millis();
  bool list = w.ask == Ask::All;
  if (w.http == 401) return fail("password");
  if (!w.http || (w.http == 200 && !w.reader.json() && !list)) {
    // Worth another try only in the middle of many questions.
    if (w.ask != Ask::Number) return fail("no_answer");
    if (++w.tries >= 3) fail("interrupted");
    return;
  }
  if (w.http != 200 || !w.reader.json()) return fail("not_tasmota");
  if (w.reader.unknown_command()) return fail("not_zigbee");
  w.tries = 0;
  if (w.ask == Ask::Node) return w.got ? finish() : fail("unknown_node");
  if (list) {
    if (w.reader.zigbee() && w.reader.complete()) return finish();
    // A list over some 4000 characters arrives as its first hundred or so.
    zlog("names", "the list is too long for one answer, going on from device %u", w.count + 1);
    w.ask = Ask::Number;
    return;
  }
  if (!w.reader.zigbee()) return fail("not_tasmota");
  if (!w.got) return finish();  // the number after the last device
  if (w.count >= MOST) {
    zlog("names", "Tasmota tells no more than %u devices", MOST);
    finish();
  }
}

static void listen() {
  Walk &w = *walk;
  for (int i = 0; i < 1460 && w.client.available(); i++) {
    char c = w.client.read();
    w.at = millis();
    if (w.in_body) {
      if (w.http != 200 || !w.reader.feed(c)) continue;
      NamedDevice v;
      if (w.reader.device(v)) keep(v);
      if (!walk) return;
    } else if (c != '\n') {
      if (c != '\r' && w.line_len < sizeof(w.line) - 1) w.line[w.line_len++] = c;
    } else {
      w.line[w.line_len] = '\0';
      if (!w.line_len) w.in_body = true;
      else if (!w.http) w.http = strncmp(w.line, "HTTP/", 5) ? -1 : atoi(w.line + 8);
      w.line_len = 0;
    }
  }
  if (w.client.available()) return;
  if (!w.client.connected() || w.reader.complete() || millis() - w.at > QUIET_MS) judge();
}

void names_loop() {
  if (!walk) return;
  if (!wifi_connected()) return fail("no_wifi");
  if (walk->asked) return listen();
  if (walk->at && millis() - walk->at < GAP_MS) return;
  question();
  if (walk->asked) return;
  if (walk->ask != Ask::Number) return fail("no_connection");
  if (++walk->tries >= 3) fail("interrupted");
}

const char *names_read(const char *host, const char *password) {
  bool same = !*host || !strcmp(host, stored("host"));
  return start(same ? stored("host") : host, *password || !same ? password : stored("password"));
}

const char *names_read_one(uint16_t node) {
  const char *why = start(stored("host"), stored("password"));
  if (*why) return why;
  walk->ask = Ask::Node;
  walk->node = node;
  return "";
}

bool names_forget() {
  drop();
  error = "";
  read_at = 0;
  LittleFS.remove(PATH);
  uint32_t rev = names_rev() + 1;
  g_settings["names"].to<JsonObject>();
  g_settings["names"]["rev"] = rev;
  return settings_save();
}

void names_stop() { drop(); }
bool names_busy() { return walk != nullptr; }
uint32_t names_rev() { return g_settings["names"]["rev"] | 0u; }

size_t names_size() {
  File f = LittleFS.open(PATH, "r");
  return f && f.size() ? f.size() - 1 : 0;
}
void names_send(void (*piece)(const char *text, size_t size)) {
  File f = LittleFS.open(PATH, "r");
  if (!f || !f.available()) return;
  f.read();  // the first comma
  char part[512];
  int n;
  while ((n = f.read((uint8_t *)part, sizeof(part))) > 0) piece(part, n);
}

const char *names_file() { return PATH; }
void names_begin() { LittleFS.remove(TMP); }

void names_status(JsonObject o) {
  o["state"] = walk ? "reading" : "idle";
  o["host"] = stored("host");
  o["rev"] = names_rev();
  if (*error) {
    o["error"] = error;
    o["tried"] = tried;
    if (error_node >= 0) o["node"] = error_node;
  }
  if (walk) {
    if (walk->ask == Ask::Node) o["node"] = walk->node;
    else if (walk->ask == Ask::Number) o["done"] = walk->count;
  }
  if (!*stored("host")) return;
  o["locked"] = *stored("password") != '\0';
  o["count"] = g_settings["names"]["count"];
  o["named"] = g_settings["names"]["named"];
  if (age() >= 0) o["age"] = age();
  if (g_settings["names"]["other"] | false) o["other"] = true;
}
