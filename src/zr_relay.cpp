// SPDX-License-Identifier: GPL-3.0-or-later
#include "zr_relay.h"

#include <BearSSLHelpers.h>

#include "zr_log.h"
#include "zr_ota.h"
#include "zr_settings.h"
#include "zr_wifi.h"
#include "zr_zigbee.h"

static const uint8_t ZCL_OK = 0x00, ZCL_FAILURE = 0x01, ZCL_NOT_AUTHORIZED = 0x7E, ZCL_INVALID_FIELD = 0x85;

// A router says it is there every 15 s or so. The stack counts the periods of
// 16 s since it last did, beginning at 3, and has no cost for the way there
// once several were missed. A neighbor whose own list is full never tells that
// cost, so one that was heard just now will do without.
static const uint8_t AGE_FRESH = 5, AGE_MAX = 9;
static bool is_near(const ZbNeighbor &n) { return n.age <= (n.out_cost ? AGE_MAX : AGE_FRESH); }

static RelayKey key;
static bool have_key = false;

// ---------- packets ----------

enum : uint8_t { HELLO = 0x01, PING, SEND, GOT_IT, LIST, WELCOME = 0x81, PONG, RESULT, HEARD, NEIGHBORS, NO_LINK = 0x8E, UNKNOWN };
static const uint16_t PACKET = 256, HEAD = 16, MAC = 16;
static const uint8_t SEND_HEAD = 15, SEND_MAX = 82, HEARD_MAX = 100;
static const uint8_t NOBODY[8] = {};

struct Session {
  bool on;
  uint8_t mine[8], bridge[8];
  uint32_t in, out;  // the counters
  uint32_t heard;    // of what devices sent, apart: a waiting one mustn't look old because of other packets
  uint32_t seen;     // which of the last 32 came, the lowest bit for `in`
  uint32_t ip;
  uint16_t port;
  uint64_t at;       // ms; when the last new packet came
  uint32_t list;     // the counter of a "list" that waits for its answer, 0: none
  uint8_t list_from;
};
static Session session, offered;  // one that was offered counts from the bridge's next packet on

// Every hello that came, copies too, and the answers that went out. Compared
// with what the bridge counts, they tell on which way packets get lost.
static uint32_t hellos = 0, welcomes = 0, hello_at = 0;  // hello_at: s since the start

static const uint32_t LINK_LOST = 180000;  // ms
static uint64_t clock_ms() { return micros64() / 1000; }  // millis() wraps after 49 days
static uint32_t seconds() { return clock_ms() / 1000; }
static bool linked() { return relay_ready() && session.on && clock_ms() - session.at < LINK_LOST; }

static uint16_t get16(const uint8_t *p) { return p[0] | (uint16_t)p[1] << 8; }
static uint32_t get32(const uint8_t *p) { return get16(p) | (uint32_t)get16(p + 2) << 16; }

// HMAC-SHA256 with the bridge's key, which is shorter than a block.
static void sign(const uint8_t *d, uint16_t n, uint8_t *mac) {
  BearSSL::HashSHA256 h;
  auto start = [&](uint8_t fill) {
    uint8_t pad[64];
    memset(pad, fill, sizeof(pad));
    for (uint8_t i = 0; i < sizeof(key.key); i++) pad[i] ^= key.key[i];
    h.begin();
    h.add(pad, sizeof(pad));
  };
  uint8_t inner[32];
  start(0x36);
  h.add(d, n);
  h.end();
  memcpy(inner, h.hash(), sizeof(inner));
  start(0x5C);
  h.add(inner, sizeof(inner));
  h.end();
  memcpy(mac, h.hash(), MAC);
}

// One packet for the bridge. What doesn't fit is left out as a whole.
class Packet {
 public:
  Packet(uint8_t type, const uint8_t *to, uint32_t counter) { bytes((const uint8_t *)"ZR", 2).u8(RELAY_VERSION).u8(type).bytes(to, 8).u32(counter); }
  Packet &u8(uint8_t v) {
    if (len < sizeof(d) - MAC) d[len++] = v;
    else full = true;
    return *this;
  }
  Packet &u16(uint16_t v) { return u8(v & 0xFF).u8(v >> 8); }
  Packet &u32(uint32_t v) { return u16(v & 0xFFFF).u16(v >> 16); }
  Packet &bytes(const uint8_t *p, uint16_t n) {
    while (n--) u8(*p++);
    return *this;
  }
  Packet &state() {
    uint32_t silent = zigbee_unconfirmed();
    return bytes(zigbee_eui(), 8).u16(zigbee_node()).u8(zigbee_online()).u8((uint8_t)wifi_signal()).u16(min(silent, (uint32_t)0xFFFF));
  }
  bool send(uint32_t ip, uint16_t port, bool with_key = true) {
    if (full) return false;
    if (with_key) sign(d, len, d + len);
    return udp_write(ip, port, d, len + (with_key ? MAC : 0));
  }
  void send() { send(session.ip, session.port); }

 private:
  uint16_t len = 0;
  bool full = false;
  uint8_t d[PACKET];
};

// ---------- to the devices ----------

enum : uint8_t { WORKING, DELIVERED, UNDELIVERED, NOT_NEAR, OFFLINE, EXPIRED, NOT_ALLOWED, TOO_MANY, OLD };
static const uint32_t GIVE_UP = 8000;  // the stack says so itself after some 5 s
static const uint8_t TAG = 0x80;        // and up: no other message has it. The NCP returns only the low byte
static const uint8_t AT_ONCE = 4;
static const uint8_t SLEEPY = 4;        // the stack's node type

// The messages of late, so that none goes out twice.
static struct Job {
  uint32_t counter;  // 0: none
  uint32_t at;       // when it came, and once it is out, when it went out
  uint16_t ttl;
  uint8_t result, lqi, tag;
  uint8_t *held;     // the packet's body, while the list of neighbors is read anew
  uint8_t held_len;
  uint16_t node, cluster;  // to whom it went, to know the answer
  uint8_t endpoint, number;
  bool answered;
} jobs[8];
static uint32_t delivered_count = 0, failed_count = 0, heard_count = 0, used_at = 0;  // for the page
static bool used = false;

static void use() { used = true, used_at = seconds(); }

static void tell(const Job &j) { Packet(RESULT, session.bridge, ++session.out).u32(j.counter).u8(j.result).u8(j.lqi).send(); }

static void finish(Job &j, uint8_t result) {
  j.result = result;
  free(j.held);
  j.held = nullptr;
  if (result == DELIVERED) delivered_count++, use();
  if (result == UNDELIVERED || result == NOT_NEAR) failed_count++, use();
  tell(j);
}

// Firmware, commissioning and keys, touchlink; and door locks and the keypads of
// alarms, whose codes would be readable on Wi-Fi.
static bool carried(uint16_t cluster) {
  return cluster != 0x0019 && cluster != 0x0015 && cluster != 0x0021 && cluster != 0x0800 && cluster != 0x1000 && cluster != 0x0101 &&
         cluster != 0x0501;
}

// Of Zigbee's own requests only those for a binding from that device to this unit.
static bool binding(const uint8_t *eui, uint16_t cluster, const uint8_t *m, uint8_t n) {
  if (cluster == 0x0033) return n == 2;
  return (cluster == 0x0021 || cluster == 0x0022) && n == 22 && !memcmp(m + 1, eui, 8) && m[12] == 3 && !memcmp(m + 13, zigbee_eui(), 8) && m[21] == 1;
}

// A node to send to. False: it isn't near, or a child that sleeps, which would
// fetch the message too late.
static bool find(const uint8_t *eui, uint16_t &node, uint8_t &lqi) {
  const ZbNeighbor *near;
  const ZbChild *kids;
  uint8_t n = zigbee_neighbors(near), k = zigbee_children(kids);
  for (uint8_t i = 0; i < n; i++)
    if (!memcmp(near[i].eui, eui, 8) && is_near(near[i])) return node = near[i].node, lqi = near[i].lqi, true;
  for (uint8_t i = 0; i < k; i++)
    if (kids[i].type != SLEEPY && !memcmp(kids[i].eui, eui, 8)) return node = kids[i].node, lqi = 0, true;
  return false;
}

// The general commands that answer one, with its own number. Anything else a
// device sends has a number of the device's.
static bool answers(uint8_t command) { return command == 0x01 || command == 0x04 || command == 0x07 || command == 0x0B; }
// Behind a manufacturer's code, if there is one.
static uint8_t number_at(const uint8_t *m) { return m[0] & 0x04 ? 3 : 1; }

// Some lamps answer at once, and a second later the stack says that nothing was
// delivered. Whoever answers a message has it.
static void note_answer(uint16_t node, uint16_t cluster, uint8_t endpoint, const uint8_t *m, uint8_t n) {
  uint8_t at = number_at(m);
  if (n < at + 2 || (m[0] & 3) || !answers(m[at + 1])) return;
  for (Job &j : jobs)
    if (j.counter && j.result == WORKING && j.tag && j.node == node && j.cluster == cluster && j.endpoint == endpoint && j.number == m[at]) j.answered = true;
}

static void start(Job &j, const uint8_t *b, uint8_t n) {
  const uint8_t *eui = b + 2, *m = b + SEND_HEAD;
  uint16_t profile = get16(b + 10), cluster = get16(b + 12), node = 0;
  uint8_t endpoint = b[14], length = n - SEND_HEAD;
  if (length > SEND_MAX || (profile ? profile != PROFILE_HA || !carried(cluster) : endpoint || !binding(eui, cluster, m, length)))
    return finish(j, NOT_ALLOWED);
  if (!zigbee_online()) return finish(j, OFFLINE);
  if (millis() - j.at >= j.ttl) return finish(j, EXPIRED);
  if (!find(eui, node, j.lqi)) {
    if (zigbee_lists_ready()) return finish(j, NOT_NEAR);
    if (j.held) return;
    j.held = (uint8_t *)malloc(n);
    if (!j.held) return finish(j, TOO_MANY);
    memcpy(j.held, b, j.held_len = n);
    return;
  }
  static uint8_t last = 0;
  j.tag = TAG | ++last;
  // Zigbee's own requests have endpoint 0, which no device's answer has.
  j.node = node, j.cluster = cluster, j.endpoint = endpoint, j.answered = false;
  j.number = length > number_at(m) ? m[number_at(m)] : 0;
  // When it can't be told whether the module took it, it may have gone out.
  if (!zigbee_send(node, profile, cluster, endpoint, j.tag, m, length)) finish(j, UNDELIVERED);
  j.at = millis();
}

// Nothing was waiting on the port at this time. What is read afterwards may
// have come right then: the unit is busy with something else for seconds at times.
static uint32_t empty_at = 0;

static void on_send(uint32_t counter, bool fresh, const uint8_t *b, uint16_t n) {
  if (n <= SEND_HEAD) return;
  Job *slot = nullptr;
  uint8_t out = 0;
  for (Job &j : jobs) {
    if (j.counter == counter) return tell(j);
    if (j.counter && j.result == WORKING) out++;
    else if (!slot || j.counter < slot->counter) slot = &j;
  }
  if (!fresh) {
    Job gone = {};
    gone.counter = counter, gone.result = OLD;
    return tell(gone);
  }
  *slot = {};
  slot->counter = counter, slot->at = empty_at, slot->ttl = get16(b);
  if (out >= AT_ONCE) return finish(*slot, TOO_MANY);
  start(*slot, b, n);
}

bool relay_sent(uint16_t tag, bool delivered) {
  if (!(tag & TAG)) return false;
  for (Job &j : jobs)
    if (j.counter && j.result == WORKING && !j.held && j.tag == (tag & 0xFF)) finish(j, delivered || j.answered ? DELIVERED : UNDELIVERED);
  return true;
}

// ---------- from the devices ----------

struct Heard {
  uint32_t at, next, counter;  // 0: not sent in this session yet
  uint16_t node, profile, cluster;
  uint8_t eui[8];
  uint8_t endpoint, lqi, tries, n;
  uint8_t m[];
};
static Heard *waiting[6];  // the oldest first
static const uint32_t KEPT = 60000;

static void drop(uint8_t i) {
  free(waiting[i]);
  for (; i + 1 < (uint8_t)(sizeof(waiting) / sizeof(*waiting)); i++) waiting[i] = waiting[i + 1];
  waiting[i] = nullptr;
}

static void whose(Heard &h) {
  const ZbNeighbor *near;
  const ZbChild *kids;
  for (uint8_t i = zigbee_neighbors(near); i--;)
    if (near[i].node == h.node) memcpy(h.eui, near[i].eui, 8);
  for (uint8_t i = zigbee_children(kids); i--;)
    if (kids[i].node == h.node) memcpy(h.eui, kids[i].eui, 8);
  if (h.node == zigbee_node()) memcpy(h.eui, zigbee_eui(), 8);
}

static void pass_on(Heard &h) {
  if (!memcmp(h.eui, NOBODY, 8)) {
    whose(h);
    if (!memcmp(h.eui, NOBODY, 8) && !zigbee_lists_ready()) return;  // in a moment
  }
  if (!h.counter) h.counter = ++session.heard;
  Packet(HEARD, session.bridge, h.counter).u32(millis() - h.at).u16(h.node).bytes(h.eui, 8).u16(h.profile).u16(h.cluster)
      .u8(h.endpoint).u8(h.lqi).bytes(h.m, h.n).send();
  h.next = millis() + (250u << min(h.tries, (uint8_t)5));  // 0.25 s, then up to 8 s
  h.tries++;
}

bool relay_heard(uint32_t at, uint16_t node, uint16_t profile, uint16_t cluster, uint8_t endpoint, uint8_t lqi, const uint8_t *m, uint8_t n) {
  if (relay_ready() && profile && n) note_answer(node, cluster, endpoint, m, n);
  if (!relay_ready() || ota_busy() || !n || n > HEARD_MAX || (profile && !carried(cluster))) return false;
  Heard *h = (Heard *)malloc(sizeof(Heard) + n);
  if (!h) return false;
  *h = {at, 0, 0, node, profile, cluster, {}, endpoint, lqi, 0, n};
  memcpy(h->m, m, n);
  whose(*h);
  uint8_t last = sizeof(waiting) / sizeof(*waiting) - 1, i = 0;
  if (waiting[last]) drop(0);
  while (waiting[i]) i++;
  waiting[i] = h;
  if (linked()) pass_on(*h);
  return true;
}

static void on_got_it(const uint8_t *b) {
  for (uint8_t i = 0; i < sizeof(waiting) / sizeof(*waiting) && waiting[i]; i++) {
    if (!waiting[i]->counter || waiting[i]->counter != get32(b)) continue;
    heard_count++;
    use();
    return drop(i);
  }
}

// ---------- the bridge ----------

static void on_list(uint32_t counter, uint8_t from) {
  const ZbNeighbor *near;
  const ZbChild *kids;
  uint8_t n = zigbee_neighbors(near), k = zigbee_children(kids);
  Packet p(NEIGHBORS, session.bridge, ++session.out);
  p.u32(counter).u8(n + k).u8(from);
  for (uint8_t i = from; i < n + k && i < from + 15; i++) {
    if (i < n) p.u16(near[i].node).bytes(near[i].eui, 8).u8(near[i].lqi).u8(is_near(near[i]) ? 2 : 3);
    else p.u16(kids[i - n].node).bytes(kids[i - n].eui, 8).u8(0).u8(1);
  }
  p.send();
}

static void on_packet(const uint8_t *d, uint16_t n, uint32_t ip, uint16_t port) {
  if (n < HEAD + MAC || n > PACKET || d[0] != 'Z' || d[1] != 'R' || d[2] != RELAY_VERSION) return;
  uint8_t type = d[3];
  const uint8_t *to = d + 4, *b = d + HEAD;
  uint8_t mac[MAC], wrong = 0;
  if (relay_ready()) sign(d, n - MAC, mac);
  for (uint8_t i = 0; i < MAC; i++) wrong |= mac[i] ^ d[n - MAC + i];
  if (!relay_ready() || wrong) {
    // Shorter than the hello, and unsigned: only for the bridge's page.
    if (type == HELLO && n == HEAD + 8 + MAC)
      Packet(NO_LINK, b, 0).u8(!settings_relay_on() ? 1 : !have_key ? 2 : 3).bytes(zigbee_eui(), 8).send(ip, port, false);
    return;
  }
  uint32_t counter = get32(d + 12);
  uint16_t len = n - HEAD - MAC;
  if (type == HELLO) {
    if (len != 8 || !memcmp(b, NOBODY, 8)) return;
    hellos++;
    hello_at = seconds();
    // One of the running session comes late: another welcome would only confuse.
    if (session.on && !memcmp(session.bridge, b, 8)) return;
    // Asked again, because the answer got lost: the same one.
    if (!offered.on || memcmp(offered.bridge, b, 8)) {
      offered = {};
      offered.on = true;
      memcpy(offered.bridge, b, 8);
      for (uint8_t &x : offered.mine) x = ESP.random();
    }
    welcomes += Packet(WELCOME, b, 0).bytes(offered.mine, 8).state().send(ip, port);
    return;
  }
  if (type > LIST || !counter) return;
  if (offered.on && !memcmp(offered.mine, to, 8)) {
    session = offered;
    offered = {};
    for (Job &j : jobs) free(j.held), j = {};
    for (Heard *h : waiting)
      if (h) h->counter = 0, h->tries = 0, h->next = millis();
    zlog("relay", "linked with the bridge over Wi-Fi");
  }
  if (!session.on || memcmp(session.mine, to, 8)) {
    Packet(UNKNOWN, to, 0).u32(counter).send(ip, port);
    return;
  }
  // One that was lost and comes again after a newer one is new all the same.
  bool newest = counter > session.in, fresh = newest || (session.in - counter < 32 && !(session.seen >> (session.in - counter) & 1));
  if (!newest && fresh) session.seen |= 1UL << (session.in - counter);
  if (newest) {
    session.seen = counter - session.in < 32 ? session.seen << (counter - session.in) | 1 : 1;
    session.in = counter;
    session.ip = ip;
    session.port = port;
    session.at = clock_ms();
  }
  if (type == SEND) on_send(counter, fresh, b, len);
  else if (type == GOT_IT && len == 4) on_got_it(b);
  else if (type == PING && !len) Packet(PONG, session.bridge, ++session.out).u32(counter).state().send();
  else if (type == LIST && len == 1) session.list = counter, session.list_from = b[0];
}

static void forget_link() {
  session = offered = {};
  for (Job &j : jobs) free(j.held), j = {};
  while (waiting[0]) drop(0);
}

void relay_begin() { have_key = settings_relay_key(key); }

bool relay_ready() { return have_key && settings_relay_on(); }

void relay_joined(const uint8_t *network) {
  if (!have_key || !memcmp(key.network, network, sizeof(key.network))) return;
  zlog("relay", "another network: the bridge's key is forgotten");
  relay_key(nullptr, 0);
}

uint8_t relay_key(const uint8_t *k, uint8_t len) {
  if (len && len != sizeof(key.key)) return ZCL_INVALID_FIELD;
  if (len && !settings_relay_on()) return ZCL_NOT_AUTHORIZED;
  const uint8_t *network = zigbee_network();
  if (len ? have_key && !memcmp(key.key, k, len) && !memcmp(key.network, network, sizeof(key.network)) : !have_key)
    return ZCL_OK;  // nothing new to write
  RelayKey fresh = {};
  if (len) memcpy(fresh.key, k, len), memcpy(fresh.network, network, sizeof(fresh.network));
  if (!settings_set_relay_key(len ? &fresh : nullptr)) return ZCL_FAILURE;
  key = fresh;
  have_key = len;
  forget_link();
  if (len) zlog("relay", "a bridge has set up the Wi-Fi link");
  else zlog("relay", "the Wi-Fi link is taken back");
  return ZCL_OK;
}

bool relay_in_use() {
  if (!linked()) return false;
  for (const Job &j : jobs)
    if (j.counter && j.result == WORKING) return true;
  return false;
}

void relay_let_go() {
  while (waiting[0]) drop(0);
  // Told when the bridge asks again: that it never went out.
  for (Job &j : jobs)
    if (j.held) free(j.held), j.held = nullptr, j.result = EXPIRED;
}

void relay_loop() {
  // An update needs the memory: what comes meanwhile isn't kept, and the
  // bridge asks again.
  bool busy = ota_busy();
  udp_listen(wifi_connected() && !busy);
  if (!relay_ready() && (session.on || waiting[0])) forget_link();
  uint8_t d[PACKET + 1];
  uint32_t ip;
  uint16_t port;
  for (uint8_t i = 0; i < 4; i++) {
    uint32_t now = millis();
    uint16_t n = udp_read(d, sizeof(d), ip, port);
    if (!n) {
      empty_at = now;
      break;
    }
    on_packet(d, n, ip, port);
  }
  if (session.list && zigbee_lists_ready()) {
    on_list(session.list, session.list_from);
    session.list = 0;
  }
  for (Job &j : jobs) {
    if (!j.counter || j.result != WORKING) continue;
    if (j.held) {
      start(j, j.held, j.held_len);
      if (j.result == WORKING && j.tag) free(j.held), j.held = nullptr;  // it is out
    } else if (millis() - j.at > GIVE_UP) finish(j, j.answered ? DELIVERED : UNDELIVERED);
  }
  uint32_t now = millis();
  while (waiting[0] && now - waiting[0]->at >= KEPT) drop(0);
  if (busy || !linked()) return;
  for (Heard *h : waiting)
    if (h && (!h->counter || (int32_t)(now - h->next) >= 0)) pass_on(*h);
}

bool relay_lost() {
  static bool told = false;
  if (linked() || !session.on || !relay_ready()) return told = false;
  if (told || ota_busy()) return false;
  return told = true;
}

void relay_status(JsonObject o) {
  o["on"] = settings_relay_on();
  o["key"] = have_key;
  o["linked"] = linked();
  if (session.on) {
    o["ago"] = (uint32_t)((clock_ms() - session.at) / 1000);
    char ip[16];
    snprintf(ip, sizeof(ip), "%u.%u.%u.%u", session.ip & 255, session.ip >> 8 & 255, session.ip >> 16 & 255, session.ip >> 24);
    o["bridge"] = ip;  // for its name on the page
  }
  if (hellos) {
    o["hellos"] = hellos;
    o["welcomes"] = welcomes;
    o["hello_ago"] = seconds() - hello_at;
  }
  if (!used) return;
  o["sent"] = delivered_count;
  o["failed"] = failed_count;
  o["heard"] = heard_count;
  o["used_ago"] = seconds() - used_at;
}
