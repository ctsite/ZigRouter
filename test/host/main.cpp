// SPDX-License-Identifier: GPL-3.0-or-later
// Runs the router logic against a made-up NCP and prints every message it
// sends as "TX <dest> <profile> <cluster> <hex>". check.mjs decodes those.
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
static std::string name_sent;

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

static void callback(uint16_t id, const EzspArgs &a) {
  EzspFrame f;
  f.id = id;
  f.len = a.len;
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

static void sent(EzspFrame &q) {
  messages++;
  q.u8();
  uint16_t dest = q.u16(), profile = q.u16(), cluster = q.u16();
  q.u8(), q.u8(), q.u16(), q.u16(), q.u8();
  uint16_t tag = q.u16();
  uint8_t n = q.u8();
  assert(n == q.left());
  printf("TX %04x %04x %04x ", dest, profile, cluster);
  for (int i = 0; i < n; i++) printf("%02x", q.d[q.pos + i]);
  // A report of attribute 0x0008 alone: a string with its length in front.
  const uint8_t *p = q.d + q.pos;
  if (cluster == 0xFCA0 && n > 7 && p[2] == 0x0A && p[3] == 0x08 && p[4] == 0 && p[5] == 0x42 && p[6] == n - 7)
    name_sent.assign((const char *)p + 7, n - 7);
  printf("\n");
  callback(0x3F, EzspArgs().u32(delivered ? 0 : 0xC26).u8(0).u16(dest).u16(profile).u16(cluster).u8(1).u8(1).u16(0).u16(0).u8(0).u16(tag & 0xFF).u8(0));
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
    case 0x28: answer(r, EzspArgs().u32(0).u8(node_type).fill(1, 8).u16(0x1A62).u8(20).u8(15).u8(0).u16(0).u8(0).u32(0)); return true;
    case 0x29: answer(r, EzspArgs().u8(1).fill(0, 8).u16(0xFFFF)); return true;
    case 0x34: sent(q); break;
    case 0x4A: {
      uint8_t i = q.u8();  // the only child sits in slot 3
      answer(r, EzspArgs().u32(i == 3 ? 0 : 0x17).fill(0xCC, 8).u8(4).u16(0x5555).u8(0).u8(0).u8(0).u32(0));
      return true;
    }
    case 0x68: assert(args.len == 2 + 16 + 16 + 1 + 8); break;
    case 0x79: {
      static const uint16_t ids[] = {0x1111, 0x0000, 0x2222};
      uint8_t i = q.u8();
      answer(r, EzspArgs().u32(0).u16(ids[i]).u8(180 + i).u8(1).u8(1).u8(3).fill(0x10 + i, 8));
      return true;
    }
    case 0x7A: answer(r, EzspArgs().u8(3)); return true;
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
  for (uint32_t end = now_ms + ms; (int32_t)(end - now_ms) > 0; now_ms += 5) zigbee_loop(), map_loop();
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
  zigbee_leave();
  run(500);
  expect("no ping without a network", zigbee_ping() ? "yes" : "no", "no");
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
