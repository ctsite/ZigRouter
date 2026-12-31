// SPDX-License-Identifier: GPL-3.0-or-later
// Runs the router logic against a made-up NCP and prints every message it
// sends as "TX <dest> <profile> <cluster> <hex>". check.mjs decodes those.
#include <openssl/hmac.h>

#include <cassert>
#include <deque>
#include <fstream>
#include <iterator>
#include <set>
#include <stdexcept>
#include <vector>

#include "Arduino.h"
#include "Updater.h"
#include "zr_clear.h"
#include "zr_efr32.h"
#include "zr_ezsp.h"
#include "zr_log.h"
#include "zr_image.h"
#include "zr_map.h"
#include "zr_names.h"
#include "zr_origin.h"
#include "zr_relay.h"
#include "zr_settings.h"
#include "zr_tasmota.h"
#include "zr_upload.h"
#include "zr_version.h"
#include "zr_zigbee.h"

static const uint64_t STARTED = 0xFFFFF000;  // so the clock wraps early in the run
static uint64_t now_ms = STARTED;
uint32_t millis() { return now_ms++; }
void delay(uint32_t ms) { now_ms += ms; }
uint64_t micros64() { return (now_ms - STARTED) * 1000; }
static bool hushed = false;
void zlog_P(const char *tag, const char *fmt, ...) {
  if (hushed) return;
  va_list a;
  va_start(a, fmt);
  printf("LOG %s ", tag);
  vprintf(fmt, a);
  printf("\n");
  va_end(a);
}
uint32_t settings_report_interval() { return 60; }
static bool signed_only = false;
bool settings_signed_only() { return signed_only; }
String wifi_hostname() { return "ZigRouter-2nd-Floor-Hallway-0001"; }  // 32, the longest
static uint32_t address = 192u << 24 | 168 << 16 | 1 << 8 | 20;
uint32_t wifi_address() { return address; }
int8_t wifi_signal() { return -64; }
bool wifi_connected() { return true; }
static std::string name_sent, after_name;
static int names_sent = 0, reports_sent = 0;
static RelayKey relay_stored;
static bool relay_has = false, relay_wanted = true;
static int relay_writes = 0;
bool settings_relay_key(RelayKey &out) { return relay_has && (out = relay_stored, true); }
bool settings_set_relay_key(const RelayKey *k) {
  relay_writes++;
  if ((relay_has = k)) relay_stored = *k;
  return true;
}
bool settings_relay_on() { return relay_wanted; }

static uint32_t resets = 0;
static bool uart_free = true;
bool efr32_uart_free() { return uart_free; }
uint32_t efr32_resets() { return resets; }
void efr32_reset() { resets++; }

// ---------- the made-up NCP ----------
static EzspLink link_state = EzspLink::Off;
static bool alive = true, stored = false, joined = false;
static int open_networks = 1;
static uint32_t scan_ends = 0;  // 0: no scan runs
static int scans = 0;
static uint32_t join_status = 0x15;
static uint8_t off_state = 0;  // the network state while not joined
static std::deque<EzspFrame> callbacks;
static bool heard = false;
static uint32_t ping_delay = 40;  // how long the parent takes to answer a ping
static int ping_every = 1;        // it answers every nth; 0: none
static int pings_seen = 0;
static std::deque<std::pair<uint32_t, uint8_t>> ping_due;
static uint16_t counters[42];     // what the NCP's radio has carried
static bool counters_known = true;
static int counters_asked = 0;
static bool delivered = true;      // whether the coordinator confirms messages
static uint8_t node_type = 2;      // what the NCP is in its network: 1 a coordinator, 2 a router
static bool leaves = true;         // whether it leaves when told to
static int messages = 0;           // it was given to send
static uint8_t network_id = 1;     // of its extended PAN ID
static bool network_told = true;   // whether it says which network it is on
static uint8_t child_type = 4;     // of its only child: 4 sleeps, 3 doesn't
static bool lonely = false;        // nobody around
static uint16_t asked = 0;         // the command it got last

// The lamp the relay is for, node 0x2222 with 0x12 all over its address.
static struct {
  uint8_t age = 3, cost = 1;
  bool near = true, hears = true, confirms = true, answers = true, obeys = true;
  uint8_t on = 0, level = 100, mode = 2;
  uint16_t mireds = 300;
  int reads = 0, commands = 0;
  int deaf_after = 0;      // that many reads; 0: never
  uint32_t answer_ms = 0;  // it takes to answer
  uint32_t confirm_ms = 0;  // and to confirm
  bool told = true;         // whether the stack says what became of a message
  std::string status;  // of the message sent last, as the unit put it
} lamp;
static std::deque<std::pair<uint32_t, EzspFrame>> later;

static void callback(uint16_t id, const EzspArgs &a) {
  EzspFrame f;
  f.id = id;
  f.len = a.len;
  f.at = now_ms;
  memcpy(f.d, a.d, a.len);
  callbacks.push_back(f);
}
static void incoming(uint16_t profile, uint16_t cluster, uint16_t from, const std::vector<uint8_t> &m) {
  callback(0x45, EzspArgs().u8(0).u16(profile).u16(cluster).u8(1).u8(profile ? 1 : 0).u16(0).u16(0).u8(0)
                     .u16(from).fill(0, 8).u8(0xFF).u8(0xFF).u8(200).u8((uint8_t)-61).u32(0).u8(m.size()).bytes(m.data(), m.size()));
}
void ezsp_connect(bool) { link_state = EzspLink::Resetting; callbacks.clear(); joined = heard = false; scan_ends = 0; }
void ezsp_stop() { link_state = EzspLink::Off; }
void ezsp_poll() {
  if (scan_ends && (int32_t)(now_ms - scan_ends) >= 0) {
    scan_ends = 0;
    for (int i = 0; i < open_networks + 1; i++)
      callback(0x1B, EzspArgs().u8(15 + i).u16(0x1A62 + i).fill(i + 1, 8).u8(i < open_networks).u8(2).u8(0).u8(200 - i).u8((uint8_t)-50));
    callback(0x1C, EzspArgs().u8(0).u32(0));
  }
  if (!ping_due.empty() && (int32_t)(now_ms - ping_due.front().first) >= 0) {
    incoming(0, 0x8002, 0x1111, {ping_due.front().second, 0, 0x11, 0x11, 0x01, 0x40, 0x8E});
    ping_due.pop_front();
  }
  if (!later.empty() && (int32_t)(now_ms - later.front().first) >= 0) {
    callbacks.push_back(later.front().second);
    callbacks.back().at = now_ms;
    later.pop_front();
  }
  if (link_state != EzspLink::Resetting) return;
  heard = alive;
  link_state = alive ? EzspLink::Up : EzspLink::Failed;
}
EzspLink ezsp_link() { return link_state; }
bool ezsp_heard() { return heard; }
uint8_t ezsp_version() { return 19; }
const char *ezsp_stack_version() { return "9.1.2.0"; }
uint32_t ezsp_dropped() { return 0; }
bool ezsp_next_callback(EzspFrame &f) {
  if (callbacks.empty()) return false;
  f = callbacks.front();
  callbacks.pop_front();
  return true;
}

static void answer(EzspFrame &r, const EzspArgs &a) {
  r.len = a.len;
  r.pos = 0;
  r.bad = false;
  memcpy(r.d, a.d, a.len);
}

// What the lamp does with a message, and what the stack says of it: undelivered
// only after it has tried for some 5 s.
static void to_lamp(uint16_t cluster, uint16_t options, uint8_t tag, const std::vector<uint8_t> &m) {
  assert(options == 0x0040);  // never one that looks for a route
  bool hears = lamp.hears && (!lamp.deaf_after || (lamp.reads < lamp.deaf_after && m[0] == 0x00));
  if (m[0] == 0x00) {
    assert(m[2] == 0x00);
    lamp.reads++;
  } else {
    assert(m[0] == 0x11 || m[2] == 0x0B);
    if (m[2] == 0x0B) return;  // the confirmation of a report
    lamp.commands++;
  }
  if (hears && m[0] == 0x11 && lamp.obeys) {
    if (cluster == 6) lamp.on = m[2] == 2 ? !lamp.on : m[2];
    if (cluster == 8) lamp.level = m[3], lamp.on = m[2] == 4 ? m[3] > 0 : lamp.on;
    if (cluster == 0x300) lamp.mireds = m[3] | m[4] << 8, lamp.mode = 2;
  }
  if (hears && lamp.answers && m[0] == 0x00) {
    std::vector<uint8_t> a = {0x18, m[1], 0x01};
    auto add = [&](std::vector<uint8_t> v) { a.insert(a.end(), v.begin(), v.end()); };
    if (cluster == 6) add({0, 0, 0, 0x10, lamp.on});
    if (cluster == 8) add({0, 0, 0, 0x20, lamp.level});
    if (cluster == 0x300) add({7, 0, 0, 0x21, (uint8_t)lamp.mireds, (uint8_t)(lamp.mireds >> 8), 8, 0, 0, 0x30, lamp.mode});
    incoming(0x0104, cluster, 0x2222, a);
    if (lamp.answer_ms) later.push_back({now_ms + lamp.answer_ms, callbacks.back()}), callbacks.pop_back();
  }
  bool ok = hears && lamp.confirms;
  callback(0x3F, EzspArgs().u32(ok ? 0 : 0xC26).u8(0).u16(0x2222).u16(0x0104).u16(cluster).u8(1).u8(1).u16(0).u16(0).u8(0).u16(tag).u8(0));
  if (!lamp.told) return callbacks.pop_back();
  if (!ok || lamp.confirm_ms) later.push_back({now_ms + (ok ? lamp.confirm_ms : 4800), callbacks.back()}), callbacks.pop_back();
}

static void sent(EzspFrame &q) {
  messages++;
  q.u8();
  uint16_t dest = q.u16(), profile = q.u16(), cluster = q.u16();
  q.u8(), q.u8();
  uint16_t options = q.u16();
  q.u16(), q.u8();
  uint16_t tag = q.u16();
  uint8_t n = q.u8();
  assert(n == q.left());
  printf("TX %04x %04x %04x ", dest, profile, cluster);
  for (int i = 0; i < n; i++) printf("%02x", q.d[q.pos + i]);
  // A report of attribute 0x0008 alone: a string with its length in front.
  const uint8_t *p = q.d + q.pos;
  if (cluster == 0xFCA0 && n > 7 && p[2] == 0x0A && p[3] == 0x08 && p[4] == 0 && p[5] == 0x42 && p[6] <= n - 7) {
    name_sent.assign((const char *)p + 7, p[6]);
    after_name.clear();
    names_sent++;
    for (int i = 7 + p[6]; i < n; i++) after_name += "0123456789abcdef"[p[i] >> 4], after_name += "0123456789abcdef"[p[i] & 15];
  }
  if (cluster == 0xFCA0 && n > 5 && p[2] == 0x0A && p[3] == 0 && p[4] == 0) reports_sent++;
  if (cluster == 0xFCA0 && n == 5 && p[2] == 0x0B) lamp.status = std::to_string(p[4]);
  printf("\n");
  if (dest == 0x2222 && profile == 0x0104) return to_lamp(cluster, options, tag & 0xFF, std::vector<uint8_t>(p, p + n));
  callback(0x3F, EzspArgs().u32(delivered ? 0 : 0xC26).u8(0).u16(dest).u16(profile).u16(cluster).u8(1).u8(1).u16(0).u16(0).u8(0).u16(tag & 0xFF).u8(0));
  if (dest == 0x2222 && (cluster == 0x21 || cluster == 0x22)) assert(options == 0x0040), incoming(0, 0x8000 | cluster, dest, {p[0], 0});
  if (cluster == 0x0002 && dest == 0x1111 && ++pings_seen && ping_every && pings_seen % ping_every == 0)
    ping_due.push_back({now_ms + ping_delay, q.d[q.pos]});
  if (cluster != 0x0031 || dest == 0x2222) return;  // 0x2222 never answers
  // A neighbor table of three entries, two to a page.
  uint8_t seq = q.d[q.pos], start = q.d[q.pos + 1];
  std::vector<uint8_t> m = {seq, 0, 3, start, (uint8_t)(start ? 1 : 2)};
  for (int i = start; i < (start ? 3 : 2); i++) {
    uint16_t node = i == 0 ? 0x1111 : i == 1 ? 0x2222 : 0x4400 + (dest & 0xFF);
    for (int k = 0; k < 8; k++) m.push_back(0xAA);
    for (int k = 0; k < 8; k++) m.push_back(node >> (k % 2 * 8));
    m.push_back(node & 0xFF), m.push_back(node >> 8);
    m.push_back(i == 2 ? 0x12 : 0x25), m.push_back(0), m.push_back(1), m.push_back(100 + i);
  }
  incoming(0, 0x8031, dest, m);
}

bool ezsp_cmd(uint16_t id, const EzspArgs &args, EzspFrame &r) {
  if (link_state != EzspLink::Up) return false;
  now_ms += 3;  // commands take time
  asked = id;
  EzspFrame q;
  q.len = args.len;
  memcpy(q.d, args.d, args.len);
  r.id = id;
  EzspArgs ok;
  ok.u32(0);
  switch (id) {
    case 0x17:
      if (stored) callback(0x19, EzspArgs().u32(0x15)), joined = true;
      answer(r, EzspArgs().u32(stored ? 0 : 0x17));
      return true;
    case 0x18: answer(r, EzspArgs().u8(joined ? 2 : off_state)); return true;
    case 0x1A:
      assert(args.len == 6 && !scan_ends);
      scans++;
      scan_ends = (now_ms + 4200) | 1;
      break;
    case 0x1F:
      assert(args.len == 1 + 8 + 2 + 1 + 1 + 1 + 2 + 1 + 4);
      callback(0x19, EzspArgs().u32(join_status));
      stored = joined = join_status == 0x15;
      break;
    case 0x20:
      if (leaves) callback(0x19, EzspArgs().u32(0x16)), stored = joined = false, node_type = 2;
      break;
    case 0x26: answer(r, EzspArgs().fill(0x5A, 8)); return true;
    case 0x27: answer(r, EzspArgs().u16(node_type == 1 ? 0 : 0x3A7C)); return true;
    case 0x28:
      if (!network_told) return answer(r, EzspArgs().u32(1)), true;
      answer(r, EzspArgs().u32(0).u8(node_type).fill(network_id, 8).u16(0x1A62).u8(20).u8(15).u8(0).u16(0).u8(0).u32(0)); return true;
    case 0x29: answer(r, EzspArgs().u8(!lonely).fill(0, 8).u16(0xFFFF)); return true;
    case 0x34: sent(q); break;
    case 0x4A: {
      uint8_t i = q.u8();  // the only child sits in slot 3
      answer(r, EzspArgs().u32(i == 3 ? 0 : 0x17).fill(0xCC, 8).u8(child_type).u16(0x5555).u8(0).u8(0).u8(0).u32(0));
      return true;
    }
    case 0x68: assert(args.len == 2 + 16 + 16 + 1 + 8); break;
    case 0x79: {
      static const uint16_t ids[] = {0x1111, 0x0000, 0x2222};
      uint8_t i = q.u8();
      if (i == 2 && !lamp.near) break;
      answer(r, EzspArgs().u32(i == 2 && !lamp.near ? 1 : 0).u16(ids[i]).u8(180 + i).u8(1).u8(i == 2 ? lamp.cost : 1).u8(i == 2 ? lamp.age : 3).fill(0x10 + i, 8));
      return true;
    }
    case 0x7A: answer(r, EzspArgs().u8(lonely ? 0 : lamp.near ? 3 : 2)); return true;
    case 0x7B: {
      uint8_t i = q.u8();
      answer(r, EzspArgs().u32(i < 4 ? 0 : 0x27).u16(i == 2 ? 0 : 0x9999).u16(0x1111).u8(i == 2 ? 0 : 3).u8(0).u8(0).u8(0));
      return true;
    }
    case 0xF1: {
      assert(args.len == 0);
      counters_asked++;
      if (!counters_known) return false;
      EzspArgs a;
      for (uint16_t v : counters) a.u16(v);
      answer(r, a);
      return true;
    }
    case 0x02: assert(args.len == 1 + 2 + 2 + 1 + 1 + 1 + 4); break;
    case 0x111: assert(args.len == 24); break;
  }
  answer(r, ok);
  return true;
}

// ---------- the test ----------
static std::string state() {
  JsonDocument d;
  zigbee_status(d.to<JsonObject>());
  std::string e = d["error"].as<const char *>();
  return std::string(d["state"].as<const char *>()) + (e.empty() ? "" : ":" + e);
}
static JsonDocument status() {
  JsonDocument d;
  zigbee_status(d.to<JsonObject>());
  return d;
}
static std::string pinged() {
  JsonDocument d = status();
  if (!d["ping"].is<JsonObject>()) return "none";
  char s[60];
  snprintf(s, sizeof(s), "%04x %d/%d%s", d["ping"]["node"].as<int>(), d["ping"]["ok"].as<int>(), d["ping"]["sent"].as<int>(),
           d["ping"]["running"].as<bool>() ? " running" : "");
  return s;
}
static void run(uint32_t ms) {
  for (uint32_t end = now_ms + ms; (int32_t)(end - now_ms) > 0; now_ms += 5) zigbee_loop(), relay_loop(), map_loop();
}
// Up to the moment the NCP is asked for something: 0x79 a neighbor, 0x4A a child.
static void until(uint16_t id) {
  asked = 0;
  for (int i = 0; i < 9000 && asked != id; i++) run(5);
  assert(asked == id);
}
// The unit is busy with something else and looks at nothing.
static void stall(uint32_t ms) { now_ms += ms; }
// Texts joined from left to right. With +, a compiler may make the last one first.
static std::string in_order(std::initializer_list<std::string> parts) {
  std::string s;
  for (auto &p : parts) s += p;
  return s;
}

static void expect(const char *what, const std::string &got, const std::string &want) {
  printf("%s %s: %s\n", got == want ? "ok  " : "FAIL", what, got.c_str());
  if (got != want) exit(1);
}

// "1000 name/model|..." and how the answer ended.
static std::string names_in(const std::string &answer) {
  NameReader r;
  NamedDevice d;
  std::string out;
  char at[8];
  r.reset();
  for (char c : answer)
    if (r.feed(c)) {
      if (!r.device(d)) out += "?|";
      else snprintf(at, sizeof(at), "%04x ", d.node), out += at + std::string(d.name) + "/" + d.model + "|";
    }
  return out + (!r.json() ? "not json" : r.unknown_command() ? "no zigbee" : !r.zigbee() ? "other" : r.complete() ? "complete" : "cut off");
}
static void test_names() {
  expect("all names", names_in(R"({"ZbStatus1":[{"Device":"0x1000","Name":"客廳主燈"},{"Device":"0x1101"},{"Device":"0xABCD","Name":"Desk"}]})"),
         "1000 客廳主燈/|1101 /|abcd Desk/|complete");
  expect("no devices", names_in(R"({"ZbStatus1":[]})"), "complete");
  expect("quotes and brackets in names", names_in(R"({"ZbStatus1":[{"Device":"0x1000","Name":"a\"}]{b\\"},{"Device":"0x1001","Name":"c"}]})"),
         R"(1000 a"}]{b\/|1001 c/|complete)");
  expect("a single device", names_in(R"({"ZbStatus2":[{"Device":"0x1000","Name":"Lamp","Names":{"1":"x"},"IEEEAddr":"0x00158D0000000001","ModelId":"RWL021","Endpoints":[1,2],"HueEmulation":false}]})"),
         "1000 Lamp/RWL021|complete");
  std::string many = R"({"ZbStatus2":[{"Device":"0x1000","Name":"Lamp","ModelId":"M","Config":[)";
  for (int i = 0; i < 200; i++) many += "\"O01\",";
  expect("a device too long to keep whole", names_in(many + "\"T01\"]}]}"), "1000 Lamp/M|complete");
  expect("a list cut after a device", names_in(R"({"ZbStatus1":[{"Device":"0x1000","Name":"Lamp"}})"), "1000 Lamp/|cut off");
  expect("a list cut inside a name", names_in(R"({"ZbStatus1":[{"Device":"0x1000","Name":"Lamp"},{"Device":"0x1001","Name":"La}})"), "1000 Lamp/|cut off");
  expect("a name cut inside a character", names_in("{\"ZbStatus1\":[{\"Device\":\"0x1000\",\"Name\":\"燈燈\xE7\x87\"}]}"), "1000 燈燈/|complete");
  expect("a name longer than fits", names_in("{\"ZbStatus1\":[{\"Device\":\"0x1000\",\"Name\":\"一二三四五六七八九十一二三四五\"}]}"), "1000 一二三四五六七八九十/|complete");
  expect("unknown device", names_in(R"({"ZbStatus":"Unknown device"})"), "complete");
  expect("Tasmota without Zigbee", names_in(R"({"Command":"Unknown","Input":"ZBSTATUS1"})"), "no zigbee");
  expect("some web page", names_in("<html>{}</html>"), "not json");
  expect("nothing", names_in(""), "not json");
}

static std::string checked(const std::string &f, size_t piece = 1436) {
  ImageCheck c;
  for (size_t at = 0; at < f.size(); at += piece) c.feed((const uint8_t *)f.data() + at, std::min(piece, f.size() - at));
  return c.whole(2097152) ? "whole" : "cut short";
}
static std::string image(size_t size, uint32_t unpacked, size_t cut) {
  std::string f(size, 'z');
  f[0] = 0x1F;
  for (int i = 0; i < 4; i++) f[size - 4 + i] = (char)(unpacked >> (8 * i));
  return checked(f.substr(0, size - cut));
}
// Heads and parts as in the core's images, with 13 bytes after the last part.
static std::string plain(size_t size, uint8_t flash = 0x30) {
  std::string f(size, 'p');
  auto put = [&](size_t at, uint8_t parts, std::vector<size_t> lengths) {
    f[at] = (char)0xE9, f[at + 1] = (char)parts, f[at + 3] = (char)flash;
    at += 8;
    for (size_t n : lengths) {
      for (int i = 0; i < 4; i++) f[at + 4 + i] = (char)(n >> (8 * i));
      at += 8 + n;
    }
  };
  put(0, 2, {3000, 464});
  put(0x1000, 3, {1200, 40, size - 0x1008 - 24 - 1240 - 13});
  return f;
}
static void test_image() {
  expect("a whole .gz", image(450000, 607824, 0), "whole");
  expect("a whole .gz whose size comes in two pieces", image(1436 * 300 + 2, 607824, 0), "whole");
  expect("a .gz without its last byte", image(450000, 607824, 1), "cut short");
  expect("half a .gz", image(450000, 607824, 225000), "cut short");
  expect("a .gz that unpacks to more than the flash", image(450000, 4000000, 0), "cut short");
  const std::string p = plain(600000);
  expect("a plain image", checked(p), "whole");
  int differ = 0, taken = 0;
  for (size_t piece = 1; piece < 40; piece++) differ += checked(plain(9000), piece) != "whole";
  expect("a plain image in pieces of any size", std::to_string(differ) + " refused", "0 refused");
  for (size_t n = 1; n < 9000 - 13; n++) taken += checked(plain(9000).substr(0, n)) == "whole";
  expect("a plain image cut short anywhere", std::to_string(taken) + " taken", "0 taken");
  std::string odd = p;
  odd[0x1000] = 0;
  expect("a plain image without the firmware proper", checked(odd), "cut short");
  expect("nothing at all", ImageCheck().whole(2097152) ? "whole" : "cut short", "cut short");
}

// The staging area and what eboot was told to do with it at the next restart.
EspClass ESP;
UpdaterClass Update;
static std::string staging;
static bool running = false, armed = false, full = false, broken = false, updating = false;
bool ota_busy() { return updating; }
void eboot_command_clear() { armed = false; }
bool UpdaterClass::begin(size_t, int) {
  if (running || full) return false;
  running = true;
  staging.clear();
  return true;
}
size_t UpdaterClass::write(uint8_t *p, size_t n) {
  if (!running || broken) return 0;
  staging.append((const char *)p, n);
  return n;
}
bool UpdaterClass::end(bool even_if_remaining) {
  bool ok = running && even_if_remaining;
  running = false;
  return ok ? armed = true : false;
}

static std::string packed(size_t size) {
  std::string f(size, 'z');
  f[0] = 0x1F;
  for (int i = 0; i < 4; i++) f[size - 4 + i] = (char)((size + 150000) >> (8 * i));
  return f;
}
static void send_file(const std::string &f, size_t bytes, size_t piece = 1436) {
  upload_start();
  for (size_t at = 0; at < std::min(bytes, f.size()); at += piece) upload_data((const uint8_t *)f.data() + at, std::min(piece, std::min(bytes, f.size()) - at));
}
static std::string outcome() { return std::string(*upload_error() ? upload_error() : "taken") + (armed ? ", installs" : ", nothing installs"); }

static void test_upload() {
  const std::string good = packed(450000), text(5000, 'h');
  const std::string bin = plain(600000), large = plain(600000, 0x40);
  expect("no file at all", outcome(), "empty, nothing installs");
  send_file(good, good.size()), upload_end();
  expect("a whole file", outcome(), "taken, installs");
  upload_aborted();
  expect("the connection drops right after it", outcome(), "aborted, nothing installs");
  upload_start();
  expect("then a request without a file", outcome(), "empty, nothing installs");
  send_file(good, good.size()), upload_end();
  send_file(good, 200000), upload_aborted();
  expect("a whole file, then one that breaks off", outcome(), "aborted, nothing installs");
  send_file(good, good.size()), upload_end();
  send_file(text, text.size()), upload_end();
  expect("a whole file and another in one form", outcome(), "not_firmware, nothing installs");
  send_file(good, good.size() - 1), upload_end();
  expect("a file cut short that arrives whole", outcome(), "verify_failed, nothing installs");
  send_file(bin, bin.size()), upload_end();
  expect("a plain image", outcome(), "taken, installs");
  send_file(bin, 3000), upload_end();
  expect("the first 3 KB of one", outcome(), "verify_failed, nothing installs");
  send_file(large, large.size()), upload_end();
  expect("an image for a larger flash", outcome(), "wrong_flash_size, nothing installs");
  broken = true, send_file(good, good.size()), upload_end(), broken = false;
  expect("a flash that takes nothing", outcome(), "write_failed, nothing installs");
  full = true, send_file(good, good.size()), upload_end(), full = false;
  expect("no room", outcome(), "no_space, nothing installs");
  upload_start(), armed = updating = true;  // an online update is in place and restarts in a moment
  send_file(good, good.size()), upload_end();
  expect("an upload while an online update restarts", outcome(), "busy, installs");
  armed = updating = false;

  srand(1);
  hushed = true;
  int installs = 0, wrong = 0;
  for (int i = 0; i < 4000; i++) {
    const std::string f = rand() % 3 ? packed(3000 + rand() % 9000) : rand() % 2 ? text : plain(9000);
    broken = !(rand() % 9);
    send_file(f, rand() % 2 ? f.size() : rand() % f.size(), 1 + rand() % 1436);
    if (rand() % 4) upload_end();
    if (!(rand() % 3)) upload_aborted();
    if (!(rand() % 5)) upload_start();
    installs += armed;
    // Whatever happened: what would be installed is a whole file, and was reported as taken.
    const std::string tail = staging.size() > 3 ? staging.substr(staging.size() - 4) : "";
    const bool gz = staging.size() > 3 && staging[0] == 0x1F, whole = gz ? tail == packed(staging.size()).substr(staging.size() - 4) : staging.size() >= 9000 - 12;
    wrong += armed && (!whole || staging == text || *upload_error());
    wrong += !armed && !*upload_error();
  }
  broken = hushed = false;
  upload_start();
  expect("4000 uploads that go wrong anywhere", std::string(installs > 500 ? "many install, " : "few install, ") + std::to_string(wrong) + " wrongly", "many install, 0 wrongly");
}

// The files test/host/signed.py made with tools/sign.py.
static void test_signature(const std::string &dir) {
  auto read = [&](const char *name) {
    std::ifstream f(dir + "/" + name, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), {});
  };
  auto send = [](const std::string &f, size_t piece = 1436) {
    send_file(f, f.size(), piece), upload_end();
    return outcome();
  };
  auto check = [](const std::string &what, const std::string &got, const std::string &want) { expect(what.c_str(), got, want); };
  const std::string text(5000, 'h');
  for (const char *end : {".bin", ".bin.gz"}) {
    const std::string ours = read((std::string("ours") + end).c_str()), theirs = read((std::string("theirs") + end).c_str()),
                      plain = read((std::string("plain") + end).c_str()), of = std::string(" ") + end;
    signed_only = true;
    check("official versions only: signed by the project," + of, send(ours), "taken, installs");
    check("signed with another key," + of, send(theirs), "bad_signature, nothing installs");
    check("not signed," + of, send(plain), "unsigned, nothing installs");
    check("cut short," + of, send(ours.substr(0, ours.size() / 2)), "verify_failed, nothing installs");
    check("only its beginning," + of, send(ours.substr(0, 100)), "verify_failed, nothing installs");
    ESP.free_block = 5000;
    check("no memory to check it," + of, send(ours), "no_memory, nothing installs");
    ESP.free_block = 30000;
    hushed = true;
    int refused = 0, taken = 0;
    for (size_t piece = 1; piece < 600; piece += 7) refused += send(ours, piece) != "taken, installs";
    // One bit changed: everywhere in the first 5 KB, then here and there.
    for (size_t at = 0; at < ours.size(); at += at < 5000 ? 1 : 97) {
      std::string f = ours;
      f[at] ^= 1 << (at % 8);
      send(f);
      taken += armed;
    }
    hushed = false;
    check("in pieces of any size," + of, std::to_string(refused) + " refused", "0 refused");
    check("one bit changed anywhere," + of, std::to_string(taken) + " taken", "0 taken");
    signed_only = false;
    check("any firmware: signed by the project," + of, send(ours), "taken, installs");
    check("signed with another key," + of, send(theirs), "taken, installs");
    check("not signed," + of, send(plain), "taken, installs");
    check("cut short," + of, send(plain.substr(0, plain.size() / 2)), "verify_failed, nothing installs");
    check("not firmware at all", send(text), "not_firmware, nothing installs");
    upload_start();
  }
}

static void test_origin() {
  auto says = [](const char *origin, const char *host) { return std::string(own_origin(origin, host) ? "takes" : "refuses"); };
  expect("a request that names no page", says("", "192.0.2.7"), "takes");
  expect("the unit's page by its address", says("http://192.0.2.7", "192.0.2.7"), "takes");
  expect("by its name, however it is written", says("http://zigrouter-7c2e.local", "ZigRouter-7C2E.local"), "takes");
  expect("in the hotspot", says("http://192.168.4.1", "192.168.4.1"), "takes");
  expect("through another port", says("http://127.0.0.1:8099", "127.0.0.1:8099"), "takes");
  for (const char *other : {"https://example.com", "http://example.com", "null", "http://192.0.2.70", "http://192.0.2.7:81", "https://192.0.2.7", "http://", "192.0.2.7", "http://192.0.2.7.example.com"})
    expect(other, says(other, "192.0.2.7"), "refuses");
  expect("a page, but no host", says("http://", ""), "refuses");
}

static void test_version() {
  // Each is newer than all before it.
  static const char *const order[] = {"0.6.1", "0.7.0-beta.0", "0.7.0-beta.1", "0.7.0-beta.2", "0.7.0-beta.9", "0.7.0-beta.10", "0.7.0", "0.7.1-beta.1", "0.7.1", "0.10.0", "1.0.0-beta.1", "1.0.0"};
  const int n = sizeof(order) / sizeof(*order);
  std::string wrong;
  for (int i = 0; i < n; i++)
    for (int j = 0; j < n; j++)
      if (version_newer(order[i], order[j]) != (i > j)) wrong += std::string(" ") + order[i] + "/" + order[j];
  expect("versions in their order", wrong, "");
  expect("any version for somebody's own build", version_newer("0.0.1-beta.1", "0.0.0") ? "newer" : "no", "newer");
  for (const char *odd : {"", "0.7", "0.7.0-", "0.7.0-beta", "0.7.0-beta.", "0.7.0-rc.1", "0.7.0-beta.1x", "0.7.0 ", "v0.7.0", "9.9.9.9"})
    expect(("not a version: " + std::string(odd)).c_str(), version_newer(odd, "0.0.0") ? "newer" : "no", "no");
}

// A sector of settings as Tasmota writes it.
static std::string tasmota_sector(const char *ssid, const char *password, uint32_t count, uint32_t version = 0x0D040003) {
  std::string s(4096, 0);
  auto put = [&](size_t at, uint32_t v, int bytes) { for (int i = 0; i < bytes; i++) s[at + i] = (char)(v >> (8 * i)); };
  put(0, 4617, 2), put(2, 4096, 2), put(4, count, 4), put(8, version, 4);
  size_t at = 0x17;
  for (const char *text : {"http://ota", "cmnd", "stat", "tele", ssid, "", password, "", "tasmota-7C2E"}) {
    memcpy(&s[at], text, strlen(text));
    at += strlen(text) + 1;
  }
  uint32_t crc = 0;  // where Tasmota starts, unlike others
  for (int i = 0; i < 4092; i++) {
    crc ^= (uint8_t)s[i];
    for (int j = 0; j < 8; j++) crc = (crc >> 1) ^ (crc & 1 ? 0xEDB88320 : 0);
  }
  put(4092, ~crc, 4);
  return s;
}
static void test_tasmota() {
  auto read = [](const std::string &s, TasmotaWifi &t) { return tasmota_parse((const uint8_t *)s.data(), s.size(), &t); };
  TasmotaWifi a, b;
  std::string one = tasmota_sector("Home", "secret", 7);
  expect("Tasmota's settings", read(one, a) ? std::string(a.ssid[0]) + "/" + a.password[0] + "/" + a.hostname : "refused", "Home/secret/tasmota-7C2E");
  expect("the same with another count", read(tasmota_sector("Home", "secret", 8), b) && b.save_flag == 8 && a.crc != b.crc ? "another checksum" : "no", "another checksum");
  one[100] ^= 1;
  expect("damaged ones", read(one, b) ? "taken" : "refused", "refused");
  expect("none without a network", read(tasmota_sector("", "", 7), b) ? "taken" : "refused", "refused");
  auto ran = [](bool wifi, bool marked, uint32_t mark, uint32_t crc) { return std::string(tasmota_ran(wifi, marked, mark, crc) ? "takes" : "keeps"); };
  expect("the first start after Tasmota", ran(false, false, 0, 5), "takes");
  expect("every start after that", ran(true, true, 5, 5), "keeps");
  expect("after an update from a version that kept no mark", ran(true, false, 0, 5), "keeps");
  expect("Tasmota ran here again", ran(true, true, 5, 6), "takes");
  expect("Tasmota after an installation by cable", ran(true, true, 0, 6), "takes");
  expect("the hotspot was used, but no network chosen", ran(false, true, 5, 5), "takes");
}

// The ways of the core's LittleFS that matter here: a folder goes with its last
// file, and a list of one that isn't there is its parent's, by the first letters.
struct FakeFs {
  std::set<std::string> files, folders;
  std::string stuck;  // can't be removed
  int lists = 0;
  struct Dir {
    std::vector<std::pair<std::string, bool>> all;
    int at = -1;
    bool next() { return ++at < (int)all.size(); }
    std::string fileName() { return all[at].first; }
    bool isDirectory() { return all[at].second; }
  };
  bool exists(const std::string &p) { return files.count(p) || folders.count(p); }
  Dir openDir(std::string dir) {
    if (++lists > 1000) throw std::runtime_error("never ends");
    std::string filter;
    if (!dir.empty() && !folders.count(dir)) filter = dir.substr(dir.rfind('/') + 1), dir = dir.substr(0, dir.rfind('/'));
    Dir d;
    for (int folder = 0; folder < 2; folder++)
      for (const std::string &p : folder ? folders : files)
        if (p.rfind('/') == dir.size() && !p.compare(0, dir.size(), dir) && !p.compare(dir.size() + 1, filter.size(), filter)) d.all.push_back({p.substr(dir.size() + 1), folder});
    return d;
  }
  bool remove(const std::string &p) {
    if (p == stuck || !exists(p) || (folders.count(p) && !openDir(p).all.empty())) return false;
    files.erase(p), folders.erase(p);
    const std::string parent = p.substr(0, p.rfind('/'));
    if (!parent.empty()) remove(parent);
    return true;
  }
  bool rmdir(const std::string &p) { return remove(p); }
};
static std::string cleared(FakeFs fs) {
  uint16_t gone = 0;
  try { gone = clear_folder(fs, "", [](const std::string &n) { return n == "settings.json" || n == "names.json"; }); }
  catch (const std::exception &e) { return e.what(); }
  std::string left = std::to_string(gone) + " gone, left:";
  for (const auto *all : {&fs.files, &fs.folders}) for (const std::string &p : *all) left += " " + p;
  return left;
}
static void test_clear() {
  expect("an empty file system", cleared({}), "0 gone, left:");
  expect("only our files", cleared({{"/names.json", "/settings.json"}, {}}), "0 gone, left: /names.json /settings.json");
  expect("Tasmota's files", cleared({{"/.settings", "/.settings.lkg", "/.drvset001", "/zbv4", "/autoexec.bat"}, {}}), "5 gone, left:");
  expect("beside ours", cleared({{"/.settings", "/names.json", "/names.tmp", "/settings.json", "/zbdata"}, {}}), "3 gone, left: /names.json /settings.json");
  expect("folders, some empty", cleared({{"/s/settings.json", "/s/t/u", "/settings.json", "/sx"}, {"/e", "/s", "/s/t"}}), "3 gone, left: /settings.json");
  expect("folders that begin alike", cleared({{"/a/x", "/ab/y", "/settings.json"}, {"/a", "/ab"}}), "2 gone, left: /settings.json");
  expect("a file that doesn't go", cleared({{"/a/b", "/settings.json"}, {"/a"}, "/a/b"}), "0 gone, left: /a/b /settings.json /a");
}

// ---------- the Wi-Fi link ----------
// The bridge: signed by OpenSSL, for a second opinion on the unit's own.
using Bytes = std::vector<uint8_t>;
static struct { Bytes d; uint32_t ip; uint16_t port; } from_unit;
static std::deque<decltype(from_unit)> to_bridge, to_unit;
static bool listens = false;
static uint8_t bridge_key[16];
static Bytes mine(8), units(8);  // the nonces
static uint32_t count = 0;
static const uint32_t HOME = 0x0A0200C0;  // 192.0.2.10, the first number in the lowest byte
void udp_listen(bool on) { listens = on; }
uint16_t udp_read(uint8_t *d, uint16_t size, uint32_t &ip, uint16_t &port) {
  if (!listens || to_unit.empty()) return 0;
  auto p = to_unit.front();
  to_unit.pop_front();
  ip = p.ip, port = p.port;
  uint16_t n = std::min<size_t>(size, p.d.size());
  memcpy(d, p.d.data(), n);
  return n;
}
static bool wifi_full = false;  // no memory for a packet
bool udp_write(uint32_t ip, uint16_t port, const uint8_t *d, uint16_t n) {
  if (!wifi_full) to_bridge.push_back({Bytes(d, d + n), ip, port});
  return !wifi_full;
}

static void add(Bytes &b, uint64_t v, int n) { while (n--) b.push_back(v & 0xFF), v >>= 8; }
static void add(Bytes &b, const Bytes &v) { b.insert(b.end(), v.begin(), v.end()); }
static uint64_t at(const Bytes &b, size_t i, int n) { uint64_t v = 0; while (n--) v = v << 8 | b.at(i + n); return v; }
static Bytes seal(Bytes b) {
  uint8_t mac[32];
  HMAC(EVP_sha256(), bridge_key, 16, b.data(), b.size(), mac, nullptr);
  b.insert(b.end(), mac, mac + 16);
  return b;
}
static Bytes packet(uint8_t type, const Bytes &to, uint32_t counter, const Bytes &body) {
  Bytes b = {'Z', 'R', 1, type};
  add(b, to), add(b, counter, 4), add(b, body);
  return seal(b);
}
static std::string hexed(const Bytes &b) {
  std::string s;
  char c[3];
  for (uint8_t v : b) snprintf(c, 3, "%02x", v), s += c;
  return s;
}
static void give(const Bytes &d, uint32_t ip = HOME, uint16_t port = 5000) { to_unit.push_back({d, ip, port}); }
// The bodies of what came, by type, once each is found well signed and for this session.
static std::vector<Bytes> came(uint8_t type, const Bytes *to = nullptr) {
  std::vector<Bytes> out;
  std::deque<decltype(from_unit)> rest;
  for (auto &p : to_bridge) {
    if (p.d[3] != type) { rest.push_back(p); continue; }
    assert(p.d.size() <= 256 && seal(Bytes(p.d.begin(), p.d.end() - 16)) == p.d);
    assert(Bytes(p.d.begin() + 4, p.d.begin() + 12) == (to ? *to : mine));
    from_unit = p;
    out.push_back(Bytes(p.d.begin() + 16, p.d.end() - 16));
  }
  to_bridge = rest;
  return out;
}
static std::string hello(uint8_t with = 0xB1) {
  for (int i = 0; i < 8; i++) mine[i] = with + i;
  to_bridge.clear();
  give(packet(0x01, Bytes(8), 0, mine));
  run(50);
  auto w = came(0x81);
  if (w.size() != 1) return "no answer";
  units.assign(w[0].begin(), w[0].begin() + 8);
  count = 0;
  return hexed(Bytes(w[0].begin() + 8, w[0].end()));
}
static std::string about() {
  JsonDocument d;
  relay_status(d.to<JsonObject>());
  return !d["on"] ? "off" : !d["key"] ? "no_key" : d["linked"] ? "linked" : "idle";
}
// How many hellos came and how many were answered since the last time asked.
static std::string greeted() {
  static int hellos = 0, welcomes = 0;
  JsonDocument d;
  relay_status(d.to<JsonObject>());
  int h = d["hellos"] | 0, w = d["welcomes"] | 0;
  std::string s = std::to_string(h - hellos) + " came, " + std::to_string(w - welcomes) + " answered";
  hellos = h, welcomes = w;
  return s + (h && d["hello_ago"].as<int>() > 1 ? ", long ago" : "");
}
static std::string ping() {
  give(packet(0x02, units, ++count, {}));
  run(50);
  auto p = came(0x82);
  return p.size() == 1 && at(p[0], 0, 4) == count ? "pong, " + about() : "no answer, " + about();
}
static const uint64_t LAMP = 0x1212121212121212;
static Bytes sending(const Bytes &m, uint64_t dev = LAMP, uint16_t cluster = 6, uint16_t ttl = 3000, uint16_t profile = 0x0104, uint8_t ep = 1) {
  Bytes b;
  add(b, ttl, 2), add(b, dev, 8), add(b, profile, 2), add(b, cluster, 2), add(b, ep, 1), add(b, m);
  return packet(0x03, units, ++count, b);
}
static std::string results() {
  static const char *names[] = {"working", "delivered", "undelivered", "not near", "offline", "expired", "not allowed", "busy", "old"};
  std::string s;
  for (auto &r : came(0x83)) s += (s.empty() ? "" : ", ") + std::string(names[r.at(4)]);
  return s.empty() ? "nothing" : s;
}
// What became of one message, and how many the lamp got.
static std::string sent_on(const Bytes &p, uint32_t ms = 100) {
  int before = lamp.commands + lamp.reads;
  give(p);
  run(ms);
  return results() + ", " + std::to_string(lamp.commands + lamp.reads - before) + "x";
}
// "<cluster>:<message>" of everything heard; confirms it unless told not to.
static std::string heard_now(bool confirm = true) {
  std::string s;
  std::vector<uint32_t> counters;
  for (auto &p : to_bridge)
    if (p.d[3] == 0x84) counters.push_back(at(p.d, 12, 4));
  auto all = came(0x84);
  for (size_t i = 0; i < all.size(); i++) {
    char head[24];
    snprintf(head, sizeof(head), "%04x:", (unsigned)at(all[i], 16, 2));
    s += (i ? " " : "") + std::string(head) + hexed(Bytes(all[i].begin() + 20, all[i].end()));
    if (!confirm) continue;
    Bytes c;
    add(c, counters[i], 4);
    give(packet(0x04, units, ++count, c));
  }
  if (confirm) run(50);
  return s.empty() ? "nothing" : s;
}
static std::string key_from(uint16_t node, const Bytes &k) {
  Bytes m = {0x01, 0x51, 0x00};
  add(m, k);
  lamp.status = "nothing";
  incoming(0x0104, 0xFCA0, node, m);
  run(100);
  return lamp.status;
}

// The packets shown in docs/wifi-link.md.
static void test_examples() {
  std::ifstream f("docs/wifi-link.md");
  std::string line, doc((std::istreambuf_iterator<char>(f)), {});
  auto shown = [&](const char *what, const Bytes &p) { expect((std::string("example: ") + what).c_str(), doc.find("| `" + hexed(p) + "` |") == std::string::npos ? "differs" : "as shown", "as shown"); };
  Bytes b = {0xB1, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB8}, r = {0xA1, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7, 0xA8}, state, body;
  add(state, 0x00124B00CAFEF00D, 8), add(state, 0x3A7C, 2), add(state, 1, 1), add(state, 0xC0, 1), add(state, 12, 2);
  shown("hello", packet(1, Bytes(8), 0, b));
  body = r, add(body, state);
  shown("welcome", packet(0x81, b, 0, body));
  shown("ping", packet(2, r, 1, {}));
  units = r, count = 1;
  shown("send", sending({0x01, 0x42, 0x02}, 0x00124B00DEADBEEF));
  body = {}, add(body, 2, 4), add(body, 1, 1), add(body, 165, 1);
  shown("result", packet(0x83, b, 2, body));
  body = {}, add(body, 40, 4), add(body, 0x5D6E, 2), add(body, 0x00124B00DEADBEEF, 8), add(body, 0x0104, 2), add(body, 6, 2), add(body, 1, 1), add(body, 165, 1), add(body, {0x18, 7, 0x0A, 0, 0, 0x10, 1});
  shown("heard", packet(0x84, b, 3, body));
  body = {}, add(body, 3, 4);
  shown("got it", packet(4, r, 3, body));
}

static void test_relay() {
  for (int i = 0; i < 16; i++) bridge_key[i] = 0x10 + i;
  const Bytes k(bridge_key, bridge_key + 16);
  test_examples();
  relay_begin();
  run(25000);
  expect("link: without a key", about() + (listens ? ", listens" : ", closed"), "no_key, listens");
  int before = messages;
  incoming(0x0104, 6, 0x2222, {0x08, 0x33, 0x0A, 0, 0, 0x10, 1});
  run(50);
  expect("a report nobody gets isn't confirmed", std::to_string(messages - before), "0");
  auto why = [] {  // unsigned, so shorter than what was asked
    for (int i = 0; i < 8; i++) mine[i] = 0xE1 + i;
    to_bridge.clear();
    give(packet(0x01, Bytes(8), 0, mine));
    run(50);
    std::string all;
    for (auto &p : to_bridge) all += hexed(p.d) + " ";
    return all;
  };
  const std::string no = "5a52018ee1e2e3e4e5e6e7e800000000";
  expect("a hello then", why(), no + "025a5a5a5a5a5a5a5a ");
  expect("a key from another device", in_order({key_from(0x4711, k), (relay_has ? ", kept" : ", ignored")}), "126, ignored");
  expect("a key of another length", key_from(0, {1, 2, 3}), "133");
  expect("no address in the report before", after_name, "");
  expect("the bridge's key", in_order({key_from(0, k), ", ", std::to_string(relay_writes)}), "0, 1");
  expect("which hears the address at once", after_name, "0900231401a8c0");
  int told = names_sent;
  address++;
  run(5000);
  expect("and of another one, once", after_name + " " + std::to_string(names_sent - told), "0900231501a8c0 1");
  address--;
  expect("the same again isn't written", in_order({key_from(0, k), ", ", std::to_string(relay_writes)}), "0, 1");
  zigbee_report_soon();
  run(3000);
  expect("the address follows the hostname", after_name, "0900231401a8c0");
  expect("and the hostname is whole", name_sent, wifi_hostname());

  // The session.
  expect("idle before the bridge calls", about(), "idle");
  expect("nobody called yet", greeted(), "0 came, 0 answered");
  expect("the welcome has the state", hello().substr(0, 24), "5a5a5a5a5a5a5a5a7c3a01c0");
  expect("not linked by a hello alone", about(), "idle");
  expect("a hello is counted", greeted(), "1 came, 1 answered");
  Bytes first = units;
  bridge_key[0]++;
  expect("a hello with another key", why(), no + "035a5a5a5a5a5a5a5a ");
  bridge_key[0]--;
  expect("which isn't counted", greeted(), "0 came, 0 answered");
  wifi_full = true;
  hello();
  wifi_full = false;
  expect("an answer that didn't go out", greeted(), "1 came, 0 answered");
  hello();
  give(packet(0x01, Bytes(8), 0, mine));
  run(50);
  auto w = came(0x81);
  expect("copies count, too", greeted(), "2 came, 2 answered");
  expect("the same hello, the same nonce", w.size() == 1 && Bytes(w[0].begin(), w[0].begin() + 8) == units ? "same" : "another", "same");
  expect("the first packet links", ping(), "pong, linked");
  Bytes bad = packet(0x02, units, ++count, {});
  bad.back() ^= 1;
  give(bad);
  bad = packet(0x02, units, ++count, {});
  bad.resize(20);
  give(bad), give(Bytes(300, 'Z')), give({}), give(packet(0x02, units, ++count, {1})), give(packet(0x07, units, ++count, {})), give(packet(0x01, Bytes(8), 0, Bytes(8)));
  run(100);
  expect("damaged and foreign packets", std::to_string(to_bridge.size()) + " answers", "0 answers");
  give(packet(0x01, Bytes(8), 0, mine));
  run(100);
  expect("its hello once more, late", in_order({std::to_string(to_bridge.size()), " answers, ", ping()}), "0 answers, pong, linked");
  expect("it came, but gets no answer", greeted(), "1 came, 0 answered");
  give(packet(0x02, first == units ? Bytes(8, 7) : first, 9, {}));
  run(50);
  Bytes other(8, 7);
  w = came(0x8F, &other);
  expect("another session is unknown", w.size() == 1 ? hexed(w[0]) : "no answer", "09000000");
  Bytes held = units;
  uint32_t held_count = count;
  hello(0xC1);
  Bytes fresh = units, new_mine = mine;
  for (int i = 0; i < 8; i++) mine[i] = 0xB1 + i;
  units = held, count = held_count;
  expect("a recorded hello changes nothing", ping(), "pong, linked");
  give(packet(0x02, units, ++count, {}), HOME + 1, 6000);
  run(50);
  came(0x82);
  expect("the bridge has another address", std::to_string(from_unit.ip - HOME) + ":" + std::to_string(from_unit.port), "1:6000");
  give(packet(0x02, units, 1, {}), HOME + 9, 1);
  run(50);
  came(0x82);
  incoming(0x0104, 6, 0x2222, {0x18, 1, 0x0A, 0, 0, 0x10, 1});
  run(50);
  heard_now();
  expect("an old packet doesn't change it", std::to_string(from_unit.ip - HOME) + ":" + std::to_string(from_unit.port), "1:6000");
  auto extra = [] { return names_sent - reports_sent; };  // each report has the name and the address after it
  int told_then = extra();
  run(170000);
  expect("the bridge has said nothing for a while", about() + ", " + std::to_string(extra() - told_then) + " told", "linked, 0 told");
  run(11000);
  expect("lost when nothing comes", about(), "idle");
  expect("which tells the address once", std::to_string(extra() - told_then) + " " + after_name, "1 0900231401a8c0");
  run(200000);
  expect("and not again", std::to_string(extra() - told_then), "1");
  expect("and there again", ping(), "pong, linked");
  run(181000);
  expect("lost once more, told once more", about() + ", " + std::to_string(extra() - told_then), "idle, 2");
  expect("and back", ping(), "pong, linked");

  // To the devices.
  lamp.on = 0;
  expect("on", in_order({sent_on(sending({0x11, 7, 1})), (lamp.on ? ", on" : ", off")}), "delivered, 1x, on");
  heard_now();
  expect("a toggle", sent_on(sending({0x11, 8, 2})), "delivered, 1x");
  Bytes same = sending({0x11, 9, 0});
  give(same);
  expect("the same packet twice at once", sent_on(same), "working, delivered, 1x");
  expect("and later", sent_on(same), "delivered, 0x");
  heard_now();
  expect("a read", in_order({sent_on(sending({0x00, 10, 0, 0, 0})), ", ", heard_now()}), "delivered, 1x, 0006:180a010000001000");
  expect("confirmed, it isn't told again", (run(9000), heard_now()), "nothing");
  give(sending({0x00, 11, 0, 0, 0}));
  give(sending({0x00, 12, 0, 0, 0}, LAMP, 8));
  give(sending({0x00, 13, 0, 7, 0}, LAMP, 0x300));
  run(100);
  expect("three at once", in_order({results(), "; ", heard_now()}), "delivered, delivered, delivered; 0006:180b010000001000 0008:180c0100000020" + hexed({lamp.level}) + " 0300:180d010700002" + "1" + hexed({(uint8_t)lamp.mireds, (uint8_t)(lamp.mireds >> 8)}) + "08000030" + hexed({lamp.mode}));

  // What isn't carried.
  Bytes longest(82, 0), longer(83, 0);
  longest[0] = longer[0] = 0x00;
  expect("the longest", sent_on(sending(longest)), "delivered, 1x");
  heard_now();
  expect("one byte more", sent_on(sending(longer), 100), "not allowed, 0x");
  expect("far more", in_order({sent_on(sending(Bytes(101, 0)), 100), "; ", sent_on(sending(Bytes(209, 0)), 100)}), "not allowed, 0x; not allowed, 0x");
  for (int c : {0x0019, 0x0015, 0x0021, 0x0800, 0x1000, 0x0101, 0x0501}) {
    char what[32];
    snprintf(what, sizeof(what), "cluster 0x%04X", c);
    expect(what, sent_on(sending({0x01, 1, 0}, LAMP, c), 100), "not allowed, 0x");
  }
  expect("without any time left", sent_on(sending({0x11, 1, 1}, LAMP, 6, 0), 100), "expired, 0x");
  expect("another profile", sent_on(sending({0x01, 1, 0}, LAMP, 6, 3000, 0xC05E), 100), "not allowed, 0x");
  expect("nothing to send", sent_on(sending({}), 100), "nothing, 0x");
  auto bind = [](uint64_t from, uint64_t to, uint16_t request = 0x21) {
    Bytes b = {0x31};
    add(b, from, 8), add(b, 1, 1), add(b, 6, 2), add(b, 3, 1), add(b, to, 8), add(b, 1, 1);
    return sending(b, LAMP, request, 3000, 0, 0);
  };
  before = messages;
  expect("a binding to this unit", in_order({sent_on(bind(LAMP, 0x5A5A5A5A5A5A5A5A), 100), ", ", heard_now()}), "delivered, 0x, 8021:3100");
  expect("undone", in_order({sent_on(bind(LAMP, 0x5A5A5A5A5A5A5A5A, 0x22), 100), ", ", heard_now()}), "delivered, 0x, 8022:3100");
  expect("which go out once", std::to_string(messages - before), "2");
  expect("a binding to another", sent_on(bind(LAMP, 0x5B5A5A5A5A5A5A5A), 100), "not allowed, 0x");
  expect("a binding of another", sent_on(bind(LAMP + 1, 0x5A5A5A5A5A5A5A5A), 100), "not allowed, 0x");
  expect("leave the network", sent_on(sending({1, 0, 0, 0, 0, 0, 0, 0, 0, 0}, LAMP, 0x34, 3000, 0, 0), 100), "not allowed, 0x");

  // A device that isn't there.
  expect("one nobody has heard of", sent_on(sending({0x11, 1, 1}, 0x00124B00DEADBEEF), 100), "not near, 0x");
  expect("a child that sleeps", sent_on(sending({0x11, 1, 1}, 0xCCCCCCCCCCCCCCCC), 100), "not near, 0x");
  lamp.age = 12;
  run(21000);
  expect("silent for a while", sent_on(sending({0x11, 1, 1}), 300), "not near, 0x");
  lamp.age = 7, lamp.cost = 0;
  run(21000);
  expect("silent for less, and without a way there", sent_on(sending({0x11, 1, 1}), 300), "not near, 0x");
  lamp.age = 4;
  run(21000);
  expect("heard just now, but it doesn't tell the cost", sent_on(sending({0x11, 1, 1}), 300), "delivered, 1x");
  heard_now();
  lamp.cost = 1, lamp.near = false;
  run(21000);
  expect("gone from the table", sent_on(sending({0x11, 1, 1}), 300), "not near, 0x");
  lamp.near = true, lamp.age = 3, lamp.hears = false;
  run(21000);
  expect("near but deaf", sent_on(sending({0x11, 1, 1}), 6000), "undelivered, 1x");
  lamp.hears = true;
  // It answers, and the stack says all the same that nothing was delivered.
  lamp.confirms = false;
  Bytes denied = sending({0x00, 0x51, 0, 0, 0});
  std::string at_once = sent_on(denied);
  expect("an answer alone is no result yet", in_order({at_once, ", ", heard_now()}), "nothing, 1x, 0006:185101000000100" + std::to_string(lamp.on));
  expect("but proves the delivery", (run(5000), results()), "delivered");
  expect("also when asked again", sent_on(denied), "delivered, 0x");
  auto after = [&](std::vector<uint8_t> m, Bytes command = {0x11, 0x52, 1}, uint16_t from = 0x2222, uint16_t cluster = 6) {
    give(sending(command));
    run(100);
    incoming(0x0104, cluster, from, m);
    run(5000);
    heard_now();
    return results();
  };
  expect("a default response", after({0x18, 0x52, 0x0B, 1, 0}), "delivered");
  expect("one with a maker's code", after({0x1C, 0x02, 0x10, 0x53, 0x0B, 1, 0}, {0x11, 0x53, 1}), "delivered");
  expect("the answer to another message", after({0x18, 0x50, 0x0B, 1, 0}), "undelivered");
  expect("a report with the same number", after({0x18, 0x52, 0x0A, 0, 0, 0x10, 1}), "undelivered");
  expect("a command with the same number", after({0x19, 0x52, 0x01, 1, 0}), "undelivered");
  expect("another device's answer", after({0x18, 0x52, 0x0B, 1, 0}, {0x11, 0x52, 1}, 0x1111), "undelivered");
  expect("one from another cluster", after({0x18, 0x52, 0x0B, 1, 0}, {0x11, 0x52, 1}, 0x2222, 8), "undelivered");
  expect("one that is cut short", after({0x18, 0x52}), "undelivered");
  lamp.confirms = true, lamp.told = false;
  give(sending({0x00, 0x54, 0, 0, 0}));
  run(100);
  heard_now();
  run(8500);
  expect("an answer, and the module never says", results(), "delivered");
  lamp.told = true, lamp.hears = false;
  expect("nothing is tried again by itself", (before = lamp.commands, run(50000), std::to_string(lamp.commands - before)), "0");
  for (int i = 0; i < 5; i++) give(sending({0x11, 1, 1}));
  before = lamp.commands;
  run(7000);
  expect("five at once", in_order({results(), ", ", std::to_string(lamp.commands - before), "x"}), "busy, undelivered, undelivered, undelivered, undelivered, 4x");
  lamp.hears = true;
  Bytes early = sending({0x11, 1, 1});
  for (int i = 0; i < 9; i++) give(sending({0x11, 2, 1})), run(50);
  results();
  expect("one that was lost and comes late", sent_on(early, 100), "delivered, 1x");
  expect("and once more", sent_on(early, 100), "delivered, 0x");
  for (int i = 0; i < 9; i++) give(sending({0x11, 2, 1})), run(50);
  results();
  expect("when its result is forgotten", sent_on(early, 100), "old, 0x");
  early = sending({0x11, 1, 1});
  Bytes later = sending({0x11, 1, 1});
  for (int i = 0; i < 30; i++) ping();
  expect("31 behind the newest", in_order({sent_on(later, 100), " ", sent_on(early, 100)}), "delivered, 1x delivered, 1x");
  early = sending({0x11, 1, 1});
  for (int i = 0; i < 32; i++) ping();
  expect("32 behind", sent_on(early, 100), "old, 0x");
  heard_now();
  // While the list of neighbors is read, the message waits.
  std::string all;
  before = lamp.commands;
  for (int i = 0; i < 50; i++) give(sending({0x11, 1, 1})), run(431);
  expect("fifty over a while", results().find("not") == std::string::npos && lamp.commands - before == 50 ? "all delivered" : "some lost", "all delivered");
  heard_now();

  // The unit was busy: a message may have waited since it last looked.
  for (int i = 0; i < 4; i++) give(packet(0x02, units, ++count, {}));
  Bytes toggle = sending({0x11, 1, 2});
  give(toggle);
  before = lamp.commands;
  stall(6000);
  run(100);
  expect("a toggle that waited too long", in_order({results(), ", ", std::to_string(lamp.commands - before), "x"}), "expired, 0x");
  expect("and once more", sent_on(toggle), "expired, 0x");
  give(sending({0x11, 1, 1}));
  stall(1500);
  expect("one that has some time left", (run(100), results()), "delivered");
  lamp.confirm_ms = 60;
  give(sending({0x11, 1, 1}, LAMP, 6, 60000));
  stall(9000);
  expect("the device has its time to confirm", (run(200), results()), "delivered");
  lamp.confirm_ms = 0;
  early = sending({0x11, 1, 2});
  Bytes ask(early.begin(), early.end() - 16);
  ask[16] = ask[17] = 0;
  expect("asked for one that never came", in_order({sent_on(seal(ask)), "; ", sent_on(early)}), "expired, 0x; expired, 0x");
  early = sending({0x11, 1, 1});
  ask = Bytes(early.begin(), early.end() - 16), ask[16] = ask[17] = 0;
  expect("asked for one that did", in_order({sent_on(early), "; ", sent_on(seal(ask))}), "delivered, 1x; delivered, 0x");
  came(0x82), heard_now();

  // The lists are read anew every 20 s.
  child_type = 3;
  run(21000);
  before = messages;
  until(0x4A);
  give(sending({0x11, 1, 1}, 0xCCCCCCCCCCCCCCCC));
  expect("to a child, while the children are read", (run(300), results()), "delivered");
  until(0x79);
  give(sending({0x11, 1, 1}, 0xCCCCCCCCCCCCCCCC)), give(sending({0x11, 1, 1}));
  expect("to both, while the neighbors are", (run(300), results()), "delivered, delivered");
  child_type = 4;
  for (uint16_t part : {0x79, 0x4A}) {
    until(part);
    give(packet(0x05, units, ++count, {0}));
    run(300);
    auto all = came(0x85);
    expect("how many there are meanwhile", all.size() == 1 ? std::to_string(all[0].at(4)) : "no answer", "4");
    until(part);
    incoming(0x0104, 6, 0x2222, {0x18, 0x50, 0x0A, 0, 0, 0x10, 1});
    run(300);
    all = came(0x84);
    expect("whose a report is meanwhile", all.empty() ? "nothing" : hexed(Bytes(all[0].begin() + 4, all[0].begin() + 14)), "22221212121212121212");
    run(61000);
    came(0x84), ping();
  }
  lonely = true;
  run(21000);
  expect("with nobody around", sent_on(sending({0x11, 1, 1})), "not near, 0x");
  lonely = false;
  run(21000);

  // What never comes back.
  lamp.told = false;
  give(sending({0x11, 1, 1}));
  run(7000);
  expect("the module doesn't say what became of it", in_order({results(), (relay_in_use() ? ", in use" : "")}), "nothing, in use");
  run(1500);
  expect("which ends after a while", in_order({results(), (relay_in_use() ? ", in use" : "")}), "undelivered");
  give(sending({0x11, 1, 1}));
  run(20);
  link_state = EzspLink::Failed;
  run(20000);
  expect("the module restarts meanwhile", in_order({results(), ", ", state()}), "undelivered, online");
  lamp.told = true;
  expect("and works again", sent_on(sending({0x11, 1, 1}), 2000), "delivered, 1x");
  until(0x79);
  early = sending({0x11, 1, 1});
  give(early);
  run(5);
  updating = true;
  relay_let_go();
  run(1000);
  updating = false;
  run(50);
  expect("one that waited when an update began", in_order({results(), "; ", sent_on(early)}), "nothing; expired, 0x");
  ping(), heard_now();

  // From the devices.
  incoming(0x0104, 6, 0x2222, {0x08, 0x33, 0x0A, 0, 0, 0x10, 1});
  before = messages;
  run(50);
  expect("a report", in_order({heard_now(false), (relay_in_use() ? ", in use" : "")}), "0006:08330a00001001");
  expect("the device gets its confirmation", std::to_string(messages - before), "1");
  run(5000);
  std::string again = heard_now(false);
  expect("told again until it is confirmed", std::to_string(std::count(again.begin(), again.end(), ':')), "4");
  run(3500);
  auto one = came(0x84);
  expect("it says how old it is", one.size() == 1 && at(one[0], 0, 4) > 7000 && at(one[0], 0, 4) < 9000 ? "some 8 s" : "wrong", "some 8 s");
  expect("and whose it is", hexed(Bytes(one[0].begin() + 4, one[0].begin() + 14)), "22221212121212121212");
  run(60000);
  came(0x84);
  run(10000);
  expect("for a minute", heard_now(), "nothing");
  incoming(0x0104, 6, 0x2222, {0x18, 0x33, 0x0A, 0, 0, 0x10, 1});
  stall(5000);
  run(50);
  one = came(0x84);
  expect("how old, when it had to wait", one.size() == 1 && at(one[0], 0, 4) >= 5000 && at(one[0], 0, 4) < 5100 ? "5 s" : "wrong", "5 s");
  run(61000);
  came(0x84), ping();
  before = messages;
  incoming(0x0104, 6, 0x2222, {0x18, 0x34, 0x0A, 0, 0, 0x10, 0});
  run(50);
  expect("one that wants no confirmation", in_order({heard_now(), ", ", std::to_string(messages - before)}), "0006:18340a00001000, 0");
  incoming(0x0104, 6, 0x2222, {0x11, 0x35, 0x02});
  run(50);
  expect("a switch's command", heard_now(), "0006:113502");
  before = messages;
  incoming(0x0104, 0x0101, 0x2222, {0x08, 0x36, 0x0A, 0, 0, 0x30, 1});
  incoming(0x0104, 0x0501, 0x2222, {0x11, 0x38, 0x00, 0x03, 0x04, '1', '2', '3', '4', 0x00});
  incoming(0x0104, 6, 0x0000, {0x18, 0x37, 0x0A, 0, 0, 0x10, 1});
  run(50);
  expect("neither a door lock, an alarm's keypad nor the coordinator", in_order({heard_now(), ", ", std::to_string(messages - before), " confirmed"}), "nothing, 0 confirmed");
  run(181000);
  for (int i = 0; i < 9; i++) incoming(0x0104, 6, 0x2222, {0x18, (uint8_t)i, 0x0A, 0, 0, 0x10, 1});
  run(50);
  expect("without a link they are kept", std::to_string(to_bridge.size()), "0");
  ping();
  expect("the last six", heard_now(), "0006:18030a00001001 0006:18040a00001001 0006:18050a00001001 0006:18060a00001001 0006:18070a00001001 0006:18080a00001001");
  delivered = false;
  zigbee_report_soon();
  run(4000);
  again = heard_now();
  expect("its own report, when Zigbee is closed", again.substr(0, 11), "fca0:18" + again.substr(7, 2) + "0a");
  delivered = true;

  // "Heard" is counted apart: other packets don't make a waiting one look old.
  auto numbers = [] {
    std::string s;
    for (auto &p : to_bridge)
      if (p.d[3] == 0x84) s += std::to_string(at(p.d, 12, 4)) + " ";
    return s;
  };
  heard_now();
  incoming(0x0104, 6, 0x2222, {0x18, 0x60, 0x0A, 0, 0, 0x10, 1});
  run(50);
  uint32_t number = atoi(numbers().c_str());
  heard_now();
  for (int i = 0; i < 40; i++) ping();
  incoming(0x0104, 6, 0x2222, {0x18, 0x61, 0x0A, 0, 0, 0x10, 0});
  run(50);
  expect("the next report has the next number", numbers() == std::to_string(number + 1) + " " ? "yes" : numbers(), "yes");
  heard_now();
  while (micros64() / 1000 % 1000 != 900) now_ms++;
  ping();
  run(179500);
  expect("linked for all of the 180 s", about(), "linked");
  run(1000);
  expect("and no longer", about(), "idle");
  ping();

  // The neighbors.
  give(packet(0x05, units, ++count, {0}));
  run(50);
  auto list = came(0x85);
  expect("the neighbors", list.size() == 1 ? hexed(Bytes(list[0].begin() + 4, list[0].end())) : "no answer",
         "0400" "11111010101010101010b402" "00001111111111111111b502" "22221212121212121212b602" "5555cccccccccccccccc0001");
  give(packet(0x05, units, ++count, {3}));
  run(50);
  list = came(0x85);
  expect("from the fourth on", list.size() == 1 ? hexed(Bytes(list[0].begin() + 4, list[0].end())) : "no answer", "0403" "5555cccccccccccccccc0001");

  // A new session, and the end.
  incoming(0x0104, 6, 0x2222, {0x18, 0x40, 0x0A, 0, 0, 0x10, 1});
  run(50);
  came(0x84);
  hello(0xD1);
  give(packet(0x02, units, ++count, {}));
  run(50);
  expect("what wasn't confirmed follows into a new session", heard_now(), "0006:18400a00001001");
  JsonDocument d;
  relay_status(d.to<JsonObject>());
  expect("the page knows", std::string(d["linked"] ? "linked" : "idle") + (d["sent"].as<int>() > 50 && d["failed"].as<int>() > 5 && d["heard"].as<int>() > 10 ? ", used" : ", unused"), "linked, used");
  expect("and where the bridge is", d["bridge"].as<std::string>(), "192.0.2.10");
  came(0x82);
  updating = true;
  run(50);
  before = messages;
  incoming(0x0104, 6, 0x2222, {0x08, 0x41, 0x0A, 0, 0, 0x10, 1});
  run(1000);
  expect("quiet while it updates", in_order({std::string(listens ? "listens, " : "closed, "), heard_now(), ", ", std::to_string(messages - before), " confirmed"}), "closed, nothing, 0 confirmed");
  updating = false;
  run(50);
  expect("and there again", in_order({std::string(listens ? "listens, " : "closed, "), ping()}), "listens, pong, linked");
  came(0x82);
  relay_wanted = false;
  run(50);
  give(packet(0x02, units, ++count, {}));
  run(50);
  expect("switched off", about() + ", " + std::to_string(came(0x82).size()), "off, 0");
  Bytes was = mine;
  expect("a hello then", why(), no + "015a5a5a5a5a5a5a5a ");
  mine = was;
  expect("takes no key then", key_from(0, {k.rbegin(), k.rend()}), "126");
  relay_wanted = true;
  run(50);
  give(packet(0x02, units, ++count, {}));
  run(50);
  expect("on again: the session is unknown", std::to_string(came(0x8F, &units).size()), "1");
  expect("told to forget it", in_order({key_from(0, {}), (relay_has ? ", kept" : ", gone")}), "0, gone");
  key_from(0, k);
  hello();
  ping();
  lamp.hears = false;
  give(sending({0x11, 1, 1}));
  run(50);
  bridge_key[0]++;
  expect("another key while a message is out", in_order({key_from(0, Bytes(bridge_key, bridge_key + 16)), (run(9000), to_bridge.clear(), ", " + hello()).substr(0, 4), ", ", ping()}), "0, 5a, pong, linked");
  lamp.hears = true;
  expect("the next one", sent_on(sending({0x11, 1, 1})), "delivered, 1x");
  (void)fresh, (void)new_mine;
}

int main(int, char **argv) {
  test_version();
  test_tasmota();
  test_clear();
  test_origin();
  test_image();
  test_upload();
  test_signature(argv[1]);
  test_names();
  zigbee_begin();
  run(2000);
  expect("starts without a network", state(), "no_network");
  open_networks = 0;
  zigbee_join();
  run(29000);
  expect("closed networks: still searching after 29 s", state(), "scanning");
  run(6000);
  expect("closed networks: gives up after 30 s", state(), "no_network:not_open");
  expect("passes in one search", std::to_string(scans), "8");
  zigbee_join();
  run(14000);
  expect("nothing open yet", state(), "scanning");
  open_networks = 1;
  run(5000);
  expect("joins a network opened during the search", state(), "online");
  zigbee_leave();
  run(500);
  expect("and leaves it", state(), "no_network");
  open_networks = 2;
  zigbee_join();
  run(5000);
  expect("two open networks", state(), "choosing");
  join_status = 0x0C1B;
  zigbee_join_found(1);
  run(500);
  expect("no network key", state(), "no_network:join_failed");
  join_status = 0x15;
  open_networks = 1;
  zigbee_join();
  run(5000);
  expect("joins the only open network", state(), "online");

  incoming(0x0104, 0x0000, 0, {0x00, 0x21, 0x00, 5, 0, 4, 0, 0, 0, 7, 0, 1, 0, 2, 0, 3, 0});
  incoming(0x0104, 0x0000, 0, {0x00, 0x22, 0x00, 6, 0, 0, 0x40, 0x99, 0x99});
  incoming(0x0104, 0xFCA0, 0, {0x10, 0x23, 0x00, 0, 0, 4, 0, 8, 0});
  incoming(0x0104, 0x0003, 0, {0x01, 0x24, 0x00, 5, 0});
  incoming(0x0104, 0x0000, 0, {0x18, 0x25, 0x0B, 0x0A, 0x00});  // a default response needs no answer
  run(20000);
  JsonDocument d;
  zigbee_status(d.to<JsonObject>());
  expect("report delivered", std::to_string(d["reports"]["ok"].as<int>()), "1");
  expect("hostname sent with the report", name_sent, wifi_hostname());
  expect("next hop", std::to_string(d["next_hop"]["node"].as<int>()), std::to_string(0x1111));
  expect("LQI of the next hop", std::to_string(d["next_hop"]["lqi"].as<int>()), "180");
  expect("children", std::to_string(d["children"].as<int>()), "1");
  run(60000);
  d.clear();
  zigbee_status(d.to<JsonObject>());
  expect("next report a minute later", std::to_string(d["reports"]["ok"].as<int>()), "2");

  auto active = []() { return std::string(zigbee_active() ? "lit" : "dark"); };
  expect("LED on a quiet network", active(), "dark");
  counters[0] += 5, counters[1] += 2;
  run(310);
  expect("LED on broadcasts", active(), "dark");
  counters[2] = 0xFFFF;
  run(310);
  expect("LED on a message received", active(), "lit");
  counters[2]++;  // wraps
  run(310);
  expect("LED on the next one", active(), "lit");
  counters[3]++;
  run(310);
  expect("LED on a message sent", active(), "lit");
  run(310);
  expect("LED when it is quiet again", active(), "dark");

  expect("no ping yet", pinged(), "none");
  expect("ping starts", zigbee_ping() ? "yes" : "no", "yes");
  expect("one at a time", zigbee_ping() ? "yes" : "no", "no");
  run(700);
  expect("two pings in", pinged(), "1111 2/2 running");
  expect("LED during a ping", active(), "lit");
  run(2000);
  expect("the parent answers", pinged(), "1111 4/4");
  expect("LED after the ping", active(), "dark");
  d = status();
  int least = d["ping"]["min"], mean = d["ping"]["avg"], most = d["ping"]["max"];
  expect("time there and back", least >= 40 && least <= mean && mean <= most && most < 80 ? "40 to 80 ms" : std::to_string(most), "40 to 80 ms");
  expect("signal of the answer", std::to_string(d["ping"]["rssi"].as<int>()), "-61");
  ping_every = 2;
  zigbee_ping();
  run(9000);
  expect("half the answers missing", pinged(), "1111 2/4");
  ping_every = 0;
  zigbee_ping();
  run(11000);
  expect("a silent parent: still trying", pinged(), "1111 0/4 running");
  run(2000);
  expect("a silent parent", pinged(), "1111 0/4");
  ping_every = 1;
  ping_delay = 3200;
  zigbee_ping();
  run(14000);
  expect("answers after the time is up don't count for the next", pinged(), "1111 0/4");
  ping_delay = 40;
  zigbee_ping();
  expect("map and ping together", map_start() ? "yes" : "no", "yes");
  run(30000);
  const MapNode *n;
  uint8_t count = map_nodes(n);
  expect("map finishes", map_state(), "done");
  // millis() comes round after 49.7 days: what is old must not look new again.
  const uint64_t before = now_ms, day = 24 * 3600000ULL;
  now_ms += 50 * day;
  expect("days since the map after 50", std::to_string(map_age() / 86400), "50");
  expect("days since the last report after 50", std::to_string(status()["reports"]["last_ago"].as<uint32_t>() / 86400), "50");
  now_ms = before;
  expect("and so does the ping", pinged(), "1111 4/4");
  std::string all;
  for (int i = 0; i < count; i++) {
    char s[24];
    snprintf(s, sizeof(s), "%04x/%u/%u ", n[i].node, n[i].type, n[i].ask);
    all += s;
  }
  // Itself, the coordinator, two routers (one silent) and three end devices.
  expect("map nodes", all, "3a7c/1/2 0000/0/2 1111/1/2 2222/1/3 5555/2/0 4400/2/0 4411/2/0 ");

  zigbee_ping();
  run(100);
  resets++;
  run(1500);
  expect("resumes after a module reset", state(), "online");
  expect("a reset ends the ping", pinged(), "none");
  uart_free = false;
  run(100);
  expect("bridge takes the UART", state(), "off");
  uart_free = true;
  run(100);
  expect("back after the bridge", state(), "online");
  counters_known = false;
  counters_asked = 0;
  run(3000);
  expect("a module without counters is asked once", std::to_string(counters_asked) + " " + active(), "1 dark");
  counters_known = true;
  callback(0x19, EzspArgs().u32(0x16));
  joined = stored = false;
  off_state = 1;
  run(5000);
  expect("told to rejoin", state(), "resuming");
  joined = stored = true;
  callback(0x19, EzspArgs().u32(0x15));
  run(100);
  expect("rejoined", state(), "online");
  callback(0x19, EzspArgs().u32(0x16));
  joined = stored = false;
  off_state = 6;
  run(1000);
  expect("being removed by the coordinator", state(), "resuming");
  off_state = 0;
  run(3000);
  expect("removed by the coordinator", state(), "no_network:removed");
  zigbee_join();
  run(5000);
  joined = stored = false;  // and nobody says so
  run(25000);
  expect("removed without a status", state(), "no_network:removed");
  zigbee_join();
  run(5000);
  expect("joins again", state(), "online");
  delivered = false;
  zigbee_report_soon();
  run(3000);
  expect("a report that didn't arrive", std::to_string(status()["reports"]["failed"].as<int>()), "1");
  delivered = true;
  map_start();
  run(30000);
  expect("a map of this network", map_state(), "done");
  zigbee_leave();
  run(500);
  expect("leaves", state(), "no_network");
  expect("and its map goes", map_state(), "idle");
  zigbee_join();
  run(5000);
  expect("reports count anew after joining", state() + " " + std::to_string(status()["reports"]["failed"].as<int>()), "online 0");
  test_relay();
  zigbee_leave();
  run(500);
  expect("no ping without a network", zigbee_ping() ? "yes" : "no", "no");
  expect("nor one from the link", sent_on(sending({0x11, 1, 1}), 100), "offline, 0x");
  zigbee_join();
  run(5000);
  expect("the same network keeps the key", relay_has ? "kept" : "gone", "kept");
  callback(0x19, EzspArgs().u32(0x16));
  joined = stored = false;
  off_state = 1;
  run(5000);
  joined = stored = true;
  callback(0x19, EzspArgs().u32(0x15));
  run(100);
  expect("so does being told to rejoin", state() + (relay_has ? ", kept" : ", gone"), "online, kept");
  resets++;
  run(1500);
  expect("and a module that starts anew", state() + (relay_has ? ", kept" : ", gone"), "online, kept");
  callback(0x19, EzspArgs().u32(0x16));
  joined = stored = false;
  off_state = 0;
  run(3000);
  expect("being removed doesn't", state() + (relay_has ? ", kept" : ", gone") + (relay_ready() ? ", ready" : ""), "no_network:removed, gone");
  zigbee_join();
  run(5000);
  expect("and the bridge can hand over another", in_order({key_from(0, Bytes(bridge_key, bridge_key + 16)), (relay_has ? ", kept" : ", gone")}), "0, kept");
  zigbee_leave();
  run(500);
  network_id = 2, network_told = false;
  zigbee_join();
  run(5000);
  expect("one that doesn't say which it is", state() + (relay_has ? ", kept" : ", gone"), "online, kept");
  zigbee_leave();
  run(500);
  network_told = true;
  zigbee_join();
  run(5000);
  expect("another one doesn't", state() + (relay_has ? ", kept" : ", gone"), "online, gone");
  zigbee_leave();
  run(500);
  // A network from before, which the module formed as a coordinator.
  stored = true;
  node_type = 1;
  resets++;
  run(2000);
  expect("a coordinator's network isn't relayed for", state(), "no_network:was_coordinator");
  messages = 0;
  incoming(0x0104, 0x0000, 0x4711, {0x00, 0x26, 0x00, 5, 0});
  run(60000);
  expect("nothing is sent in it", std::to_string(messages), "0");
  expect("and it stays", state() + (stored ? ", stored" : ", gone"), "no_network:was_coordinator, stored");
  resets++;
  run(2000);
  expect("over a restart as well", state(), "no_network:was_coordinator");
  expect("no ping there", zigbee_ping() ? "yes" : "no", "no");
  leaves = false;
  zigbee_join();
  expect("joining leaves it first", state(), "leaving");
  run(11000);
  expect("a module that doesn't leave", state(), "no_network:was_coordinator");
  leaves = true;
  open_networks = 0;
  zigbee_join();
  run(1000);
  expect("then searches", state(), "scanning");
  run(35000);
  expect("none open: the old one is gone all the same", state() + (stored ? ", stored" : ", gone"), "no_network:not_open, gone");
  stored = true, node_type = 1;
  resets++;
  run(2000);
  open_networks = 1;
  zigbee_join();
  run(6000);
  expect("and joins as a router", state() + " " + std::to_string(zigbee_node()), "online 14972");
  zigbee_leave();
  run(2000);
  expect("leaving alone doesn't search", state(), "no_network");
  alive = false;
  resets++;
  run(15000);
  expect("a module that stops answering", state(), "no_answer");
  alive = true;
  run(61000);
  expect("and answers again", state(), "no_network");
  return 0;
}
