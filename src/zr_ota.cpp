// SPDX-License-Identifier: GPL-3.0-or-later
#include "zr_ota.h"

#include <CertStoreBearSSL.h>
#include <Updater.h>
#include <WiFiClientSecure.h>
#include <time.h>

#include <memory>
#include <new>

#include "zr_efr32.h"
#include "zr_ezsp.h"
#include "zr_log.h"
#include "zr_map.h"
#include "zr_names.h"
#include "zr_relay.h"
#include "zr_settings.h"
#include "zr_signature.h"
#include "zr_version.h"
#include "zr_web.h"
#include "zr_wifi.h"
#include "zr_zigbee.h"

#include "update_roots.h"  // made of certs/update_roots.pem by tools/pio_pre.py

#ifdef ZR_OTA_FEED
static const bool WAY_BACK = false;  // what its own server has isn't the official version
#ifndef ZR_OTA_BETA_FEED
#define ZR_OTA_BETA_FEED ""          // it has one channel then
#endif
#else
// By the repository's number, which stays when its name or owner changes. The
// files are on a branch: those of a release come from a server that doesn't
// agree to TLS records small enough for this chip.
#define ZR_OTA_FEED "/repositories/1513557847/contents/update.json?ref=updates"
#define ZR_OTA_BETA_FEED "/repositories/1513557847/contents/beta.json?ref=updates"
static const bool WAY_BACK = !ZR_OFFICIAL;
#endif
static const char HOST[] = "api.github.com";

// The roots GitHub's certificate may lead to (certs/update_roots.pem). BearSSL
// asks for one by the hash of its name, so only that one is ever in memory:
// all of them took 4 KB when they were two.
class Roots : public BearSSL::CertStoreBase {
 public:
  bool no_memory = false;  // for one: BearSSL then says that it isn't trusted
  void installCertStore(br_x509_minimal_context *c) override { br_x509_minimal_set_dynamic(c, this, find, drop); }

 private:
  std::unique_ptr<BearSSL::X509List> found;

  static const br_x509_trust_anchor *find(void *self, void *name, size_t len) {
    Roots &me = *static_cast<Roots *>(self);
    for (const auto &r : UPDATE_ROOTS) {
      if (len != sizeof(r.name) || memcmp_P(name, r.name, len)) continue;
      me.no_memory = true;
      // It reads the certificate from flash itself.
      me.found.reset(new (std::nothrow) BearSSL::X509List((const uint8_t *)pgm_read_ptr(&r.der), pgm_read_word(&r.size)));
      if (!me.found || !me.found->getCount()) return nullptr;
      me.no_memory = false;
      // Its name has to be the hash, too: that is what BearSSL compares here.
      br_x509_trust_anchor *root = const_cast<br_x509_trust_anchor *>(me.found->getTrustAnchors());
      memcpy(root->dn.data, name, len);
      root->dn.len = len;
      return root;
    }
    return nullptr;
  }
  static void drop(void *self, const br_x509_trust_anchor *) { static_cast<Roots *>(self)->found.reset(); }
};

static const uint32_t QUIET_MS = 15000;         // no data for this long: give up
static const uint64_t MINUTE_US = 60000000ULL, HOUR_US = 60 * MINUTE_US, DAY_US = 24 * HOUR_US;
static const time_t CLOCK_SET = 1797811200;     // 2026-12-21; an unset clock says 1970

enum class State : uint8_t { Idle, Checking, Downloading, Restarting };
enum class Phase : uint8_t { Waiting, Header, Body };
static State state = State::Idle;
static Phase phase = Phase::Waiting;
static uint32_t phase_at = 0, heard_at = 0;
// The next check nobody asked for. It may stay due for weeks, with no Wi-Fi or
// the serial bridge on; millis() would then take it for one still to come.
static uint64_t auto_at = 0;  // 0: not chosen since the start
static bool by_hand = false, clock_asked = false;
static const char *error = "";
static bool failed_install = false;  // the next check of its own leaves that error on the page
static bool checked = false;
static uint64_t checked_at = 0;

static struct {
  char version[20];
  char md5[33];
  uint32_t size;
  String path, notes;  // notes: bullets by language, as JSON
} offer;

// The connection takes about 16 KB of the 31 KB free and an image's buffer 4
// more, so it lives only while it is used, and the web server answers briefly
// or not at all meanwhile: the full status alone ran the memory out.
struct Link {
  Roots roots;
  BearSSL::WiFiClientSecureCtx client;       // WiFiClientSecure would not pass setTimeout on
};
static std::unique_ptr<Link> net;
static std::unique_ptr<SignatureCheck> signature;  // of an image that has to have one
static char line[96];
static uint8_t line_len = 0;
static int http_status = 0;
static uint32_t length = 0, received = 0, lowest = 0;
static uint32_t part_from = 0;     // where this connection's part of the image begins
static uint8_t parts = 0, idle_parts = 0;  // connections taken for an image, and how many in a row brought nothing
static String body;

static bool told = false;  // a page knows of this state
static uint32_t told_at = 0;

// The daily check nobody asked for gives way to whoever presses a button.
static bool checking_by_itself() { return state == State::Checking && !by_hand; }

static void enter(State s) {
  state = s;
  phase = Phase::Waiting;
  phase_at = millis();
  told = false;
}

static void close_link() {
  net.reset();
  body = String();
}

static void fail(const char *why) {
  zlog("ota", "%s failed: %s", state == State::Checking ? "check" : "update", why);
  // What nobody asked for isn't reported as an error on the page.
  if (by_hand || !failed_install) error = by_hand ? why : "";
  failed_install = state == State::Downloading;
  if (Update.isRunning()) Update.end(false);
  signature.reset();
  close_link();
  // An install gave up the release's notes: ask for them again soon.
  auto_at = micros64() + (state == State::Downloading ? MINUTE_US : HOUR_US);
  enter(State::Idle);
}

bool ota_has_beta() { return sizeof(ZR_OTA_BETA_FEED) > 1; }
static bool on_beta() { return ota_has_beta() && settings_beta(); }

// GitHub may close the connection before a slow reader has everything: seen
// after 17 to 64 s, with 85 to 99% of an image received. So a download goes on
// from where it was cut off, on a new connection. The checksum and the
// signature cover the whole file.
static bool go_on() {
  if (state != State::Downloading || !received) return false;
  idle_parts = received > part_from ? 0 : idle_parts + 1;
  if (idle_parts >= 3 || ++parts >= 10) return false;
  zlog("ota", "cut off at %u of %u bytes, going on", (unsigned)received, (unsigned)offer.size);
  close_link();
  phase = Phase::Waiting;
  phase_at = millis();
  return true;
}

// Connecting blocks the main loop: 4 s normally, 5 s when nobody answers, 15 s
// when the server accepts and then says nothing. The NCP resets when its host is
// silent that long, so the link to it is served from inside the wait.
static bool connect_serving_ncp(BearSSL::WiFiClientSecureCtx &c) {
  bool up = false;
  ezsp_serve_during([&]() { up = c.connect(HOST, 443); });
  return up;
}

static void open_link(const char *path) {
  // Drawing a map again takes minutes: its own check leaves a fresh one alone.
  if (ESP.getFreeHeap() < 24000 && (by_hand || map_age() > 3600)) map_drop();
  if (ESP.getFreeHeap() < 24000) return fail("no_memory");
  net.reset(new (std::nothrow) Link);
  if (!net) return fail("no_memory");
  BearSSL::WiFiClientSecureCtx &c = net->client;
  c.setCertStore(&net->roots);
  c.setBufferSizes(1024, 512);  // the server agrees to records this small
  c.setTimeout(5000);  // for the TCP connection; the handshake has its own 15 s
  uint32_t t0 = millis();
  if (!connect_serving_ncp(c)) {
    char text[64] = "";
    int e = c.getLastSSLError(text, sizeof(text));
    if (e) zlog("ota", "%s: TLS error %d, %s", HOST, e, text);
    if (net->roots.no_memory) return fail("no_memory");
    part_from = received;
    if (!(e >= 32 && e <= 62) && go_on()) return;
    return fail(e >= 32 && e <= 62 ? "bad_certificate" : "no_connection");  // BearSSL's X.509 errors
  }
  zlog("ota", "connected to %s in %u ms, %u bytes free", HOST, (unsigned)(millis() - t0), (unsigned)ESP.getFreeHeap());
  // GitHub wants a User-Agent, and sends the file itself only when asked to.
  // No X-GitHub-Api-Version: one that GitHub has retired gets an error.
  c.printf_P(PSTR("GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: ZigRouter\r\nAccept: application/vnd.github.raw\r\n"
                  "Connection: close\r\n"), path, HOST);
  if (state == State::Checking) received = 0;
  if (received) c.printf_P(PSTR("Range: bytes=%u-\r\n"), (unsigned)received);
  c.print(F("\r\n"));
  part_from = received;
  line_len = 0;
  http_status = 0;
  length = 0;
  if (!received) lowest = ESP.getFreeHeap();
  phase = Phase::Header;
  heard_at = millis();
}

static void take_manifest() {
  JsonDocument d;
  bool ok = !deserializeJson(d, body);
  const char *version = d["version"] | "", *md5 = d["md5"] | "", *path = d["path"] | "";
  uint32_t size = d["size"] | 0;
  ok = ok && strlen(version) < sizeof(offer.version) && strlen(md5) == 32 && path[0] == '/' && size;
  if (!ok) return fail("bad_answer");
  offer.version[0] = '\0';
  offer.notes = String();
  if (version_newer(version, WAY_BACK ? "0.0.0" : ZR_VERSION)) {
    strlcpy(offer.version, version, sizeof(offer.version));
    strlcpy(offer.md5, md5, sizeof(offer.md5));
    offer.size = size;
    offer.path = path;
    if (d["notes"].is<JsonObject>()) serializeJson(d["notes"], offer.notes);
  }
  zlog("ota", "newest %s is %s, this is %s", on_beta() ? "beta" : "release", version, ZR_VERSION);
  checked = true;
  checked_at = micros64();
  if (by_hand || !failed_install) error = "";
  failed_install = false;
  close_link();
  auto_at = micros64() + DAY_US;
  enter(State::Idle);
}

static void start_body() {
  if (http_status != (received ? 206 : 200)) {
    zlog("ota", "the server answered %d", http_status);
    // Who doesn't sign in gets 60 answers an hour, all devices of a home together.
    if (http_status == 403 || http_status == 429) return fail("too_many");
    return fail(http_status >= 500 ? "no_answer" : "bad_answer");
  }
  if (state == State::Checking) {
    if (!length || length > 4096 || !body.reserve(length)) return fail("bad_answer");
  } else {
    if (length != offer.size - received) return fail("wrong_checksum");
    length = offer.size;
    if (received) {
      phase = Phase::Body;
      return;
    }
    // The way back leads to an official version, whatever the switch says.
    if (WAY_BACK || settings_signed_only()) {
      signature.reset(new (std::nothrow) SignatureCheck);
      if (!signature) return fail("no_memory");
    }
    if (!Update.begin(length, U_FLASH)) return fail("no_space");
    Update.setMD5(offer.md5);
  }
  phase = Phase::Body;
}

static void read_header() {
  BearSSL::WiFiClientSecureCtx &c = net->client;
  for (int i = 0; i < 1024 && phase == Phase::Header && c.available(); i++) {
    heard_at = millis();
    char ch = c.read();
    if (ch != '\n') {
      if (ch != '\r' && line_len < sizeof(line) - 1) line[line_len++] = ch;
      continue;
    }
    line[line_len] = '\0';
    bool end = !line_len;
    line_len = 0;
    if (end) return start_body();
    if (!http_status) {
      const char *space = strchr(line, ' ');
      http_status = space ? atoi(space + 1) : -1;
    } else if (!strncasecmp_P(line, PSTR("content-length:"), 15)) {
      length = strtoul(line + 15, nullptr, 10);
    }
  }
}

static void finish_download() {
  close_link();  // the signature takes some of its memory
  if (signature) {
    const char *why = signature->verdict();
    if (*why) return fail(why);
    signature.reset();
  }
  if (!Update.end()) {
    zlog("ota", "image refused: %s", Update.getErrorString().c_str());
    return fail(Update.getError() == UPDATE_ERROR_MD5 ? "wrong_checksum" : "write_failed");
  }
  zlog("ota", "%s is in place, restarting; at least %u bytes stayed free", offer.version, (unsigned)lowest);
  enter(State::Restarting);
}

static void read_body() {
  BearSSL::WiFiClientSecureCtx &c = net->client;
  uint8_t buf[512];
  for (int i = 0; i < 4 && received < length; i++) {
    int n = c.available();
    if (n <= 0) return;
    n = c.read(buf, min((uint32_t)n, min((uint32_t)sizeof(buf), length - received)));
    if (n <= 0) return;
    heard_at = millis();
    if (state == State::Checking) {
      body.concat((const char *)buf, n);
    } else {
      if (!received && buf[0] != 0x1F) return fail("wrong_checksum");  // not gzip
      if (Update.write(buf, n) != (size_t)n) return fail("write_failed");
      if (signature) signature->feed(buf, n);
    }
    received += n;
  }
  if (received < length) return;
  if (state == State::Checking) take_manifest();
  else finish_download();
}

// What a check nobody asked for must not hold up.
static bool in_use() {
  return web_restarting() || zigbee_busy() || names_busy() || map_running() || relay_in_use() || !efr32_uart_free();
}

void ota_loop() {
  uint32_t now = millis();
  if (state == State::Idle) {
    if (!auto_at) {
      // 5 to 15 minutes after the start, by chance: when the power returns, not
      // all routers of a home connect at once, nor while the network settles.
      uint32_t wait = 5 * 60 + secureRandom(10 * 60);
      auto_at = micros64() + wait * 1000000ULL;
      zlog("ota", "first check for updates in %u s", (unsigned)wait);
    }
    if (micros64() < auto_at || !wifi_connected() || in_use()) return;
    by_hand = false;
    enter(State::Checking);
    return;
  }
  if (state == State::Restarting) {
    // Late enough for the page to see this state and wait for the restart.
    if (phase == Phase::Waiting && now - phase_at > 2500) {
      phase = Phase::Body;
      web_restart_soon();
    }
    return;
  }
  if (phase == Phase::Waiting) {
    // Connecting may keep everyone waiting for 20 s. A page that is open hears
    // of a check nobody asked for first, or it would call the unit unreachable.
    // An answer needs a moment to leave: nothing is sent while a connection is worked out.
    if (now - phase_at < 300 || (told && millis() - told_at < 300)) return;
    if (checking_by_itself()) {
      if (in_use()) return enter(State::Idle);  // someone started something meanwhile: still due, after that
      if (!told && now - phase_at < 4000) return;
    }
    if (!wifi_connected()) return fail("no_wifi");
    if (time(nullptr) < CLOCK_SET) {  // certificates can't be checked without the date
      if (now - phase_at > 12000) return fail("no_time");
      if (now - phase_at > 3000 && !clock_asked) {
        clock_asked = true;
        configTime(0, 0, "pool.ntp.org", "time.google.com");
      }
      return;
    }
    return open_link(state != State::Checking ? offer.path.c_str() : on_beta() ? ZR_OTA_BETA_FEED : ZR_OTA_FEED);
  }
  if (phase == Phase::Header) read_header();
  else read_body();
  if (!net) return;
  lowest = min(lowest, ESP.getFreeHeap());
  now = millis();
  bool gone = !net->client.connected() && !net->client.available();
  if ((gone || now - heard_at > QUIET_MS) && !go_on()) fail(state == State::Checking ? "no_answer" : "interrupted");
}

bool ota_check() {
  if (state != State::Idle && !checking_by_itself()) return false;
  names_stop();  // there isn't memory for both
  by_hand = true;
  error = "";
  if (state == State::Idle) enter(State::Checking);
  return true;
}

// For another channel: what the one before had is no offer any more.
bool ota_forget() {
  if (state != State::Idle && !checking_by_itself()) return false;
  if (state != State::Idle) {
    close_link();
    enter(State::Idle);
  }
  offer.version[0] = '\0';
  offer.notes = String();
  checked = false;
  error = "";
  return true;
}

const char *ota_install(const char *version) {
  if (web_restarting() || (state != State::Idle && !checking_by_itself())) return "busy";
  if (!offer.version[0] || strcmp(version, offer.version)) return "changed";
  if (!efr32_uart_free()) return "in_use";  // the restart would cut off whoever flashes the module
  // The download needs the memory, and the restart after it ends both anyway.
  close_link();
  names_stop();
  map_drop();
  relay_let_go();
  offer.notes = String();
  by_hand = true;
  error = "";
  received = 0;
  parts = idle_parts = 0;
  zlog("ota", "installing %s, %u bytes", offer.version, (unsigned)offer.size);
  enter(State::Downloading);
  return "";
}

// While its own check only waits to begin, it gives way to anything.
bool ota_busy() { return state != State::Idle && !(checking_by_itself() && phase == Phase::Waiting); }
void ota_told() {
  if (!told) told_at = millis();
  told = true;
}
bool ota_installing() { return state == State::Downloading || state == State::Restarting; }

static const char *const NAMES[] = {"idle", "checking", "downloading", "restarting"};

void ota_progress(char *text, size_t size) {
  snprintf_P(text, size, PSTR("{\"update\":{\"state\":\"%s\",\"version\":\"%s\",\"size\":%u,\"done\":%u}}"), NAMES[(int)state],
             offer.version, (unsigned)offer.size, (unsigned)(state == State::Checking ? 0 : received));
}

void ota_status(JsonObject o) {
  o["state"] = NAMES[(int)state];
  o["error"] = error;
  o["host"] = HOST;
  if (ota_has_beta()) o["channel"] = settings_beta() ? "beta" : "stable";
  if (checked) o["checked_ago"] = (uint32_t)((micros64() - checked_at) / 1000000);
  if (!offer.version[0]) return;
  o["version"] = offer.version;
  o["size"] = offer.size;
  if (WAY_BACK) o["back"] = true;
  if (offer.notes.length()) o["notes"] = serialized(offer.notes);
}
