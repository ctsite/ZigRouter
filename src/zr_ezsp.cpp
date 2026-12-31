// SPDX-License-Identifier: GPL-3.0-or-later
#include "zr_ezsp.h"

#include <Schedule.h>

#include "zr_efr32.h"
#include "zr_log.h"

static const uint8_t FLAG = 0x7E, ESC = 0x7D, XON = 0x11, XOFF = 0x13, SUB = 0x18, CAN = 0x1A;
static const uint8_t C_RST = 0xC0, C_RSTACK = 0xC1, C_ERROR = 0xC2;
static const uint8_t PROTOCOL = 19;       // the newest frame formats this host speaks
static const uint8_t PROTOCOL_MIN = 14;   // where the 32-bit status codes start
static const uint16_t CMD_VERSION = 0x0000, CMD_INVALID = 0x0058;
static const uint32_t ACK_TIMEOUT = 800, RSTACK_TIMEOUT = 3000;

static EzspLink link = EzspLink::Off;
static uint32_t waiting_since = 0;        // for an RSTACK
static uint8_t reset_tries = 0;
static bool ready = false;                // the version handshake is done
static bool resync = false;               // an RSTACK came while it ran
static bool heard = false;

static uint8_t rx[256];
static uint16_t rx_len = 0;
static bool rx_esc = false, rx_skip = false, rejecting = false;
static uint8_t rx_num = 0;                // number of the next DATA frame expected

static uint8_t tx[224];                   // the DATA frame in flight, already randomized
static uint8_t tx_len = 0, tx_num = 0;    // tx_num: its frame number
static bool tx_waiting = false, tx_nak = false;

static uint8_t seq = 0;
static EzspFrame *want = nullptr;         // where the awaited reply goes
static uint8_t want_seq = 0;
static bool want_legacy = false, got = false;

static uint8_t cbq[2048];                 // callbacks: when it came (4), length, id (2), parameters
static uint16_t cb_head = 0, cb_used = 0;
static uint32_t cb_dropped = 0;

static uint8_t proto = 0;
static char stack_version[20] = "";

static uint16_t crc16(uint16_t crc, uint8_t b) {
  crc ^= (uint16_t)b << 8;
  for (int i = 0; i < 8; i++) crc = crc & 0x8000 ? (crc << 1) ^ 0x1021 : crc << 1;
  return crc;
}

static void put(uint8_t b) {
  if (b == FLAG || b == ESC || b == XON || b == XOFF || b == SUB || b == CAN) {
    efr32_write(ESC);
    b ^= 0x20;
  }
  efr32_write(b);
}

static void send_frame(uint8_t control, const uint8_t *p, size_t n) {
  uint16_t crc = crc16(0xFFFF, control);
  put(control);
  for (size_t i = 0; i < n; i++) {
    put(p[i]);
    crc = crc16(crc, p[i]);
  }
  put(crc >> 8);
  put(crc & 0xFF);
  efr32_write(FLAG);
}

static void randomize(uint8_t *p, size_t n) {
  uint8_t r = 0x42;
  while (n--) {
    *p++ ^= r;
    r = r & 1 ? (r >> 1) ^ 0xB8 : r >> 1;
  }
}

static void send_data(bool again) { send_frame(tx_num << 4 | (again ? 0x08 : 0) | rx_num, tx, tx_len); }

static void queue_callback(uint16_t id, const uint8_t *p, uint8_t n) {
  if (cb_used + n + 7u > sizeof(cbq)) {
    cb_dropped++;
    return;
  }
  auto push = [](uint8_t b) { cbq[(cb_head + cb_used++) % sizeof(cbq)] = b; };
  for (uint32_t i = 0, now = millis(); i < 4; i++, now >>= 8) push(now);
  push(n);
  push(id & 0xFF);
  push(id >> 8);
  while (n--) push(*p++);
}

static void take_ezsp(const uint8_t *p, size_t n) {
  if (n > sizeof(EzspFrame::d)) return;
  if (want && want_legacy && n >= 7 && p[0] == want_seq && p[2] == 0) {
    // The first version reply uses the old header: sequence, control, id.
    want->id = CMD_VERSION;
    want->len = n - 3;
    memcpy(want->d, p + 3, n - 3);
    got = true;
    return;
  }
  if (n < 5) return;
  uint16_t id = p[3] | (uint16_t)p[4] << 8;
  if (p[1] & 0x18) {
    queue_callback(id, p + 5, n - 5);
  } else if (want && p[0] == want_seq) {
    want->id = id;
    want->len = n - 5;
    memcpy(want->d, p + 5, n - 5);
    got = true;
  }
}

static void lost(const char *why) {
  if (link == EzspLink::Up) zlog("ezsp", "link lost: %s", why);
  link = EzspLink::Failed;
}

static void take_ack(uint8_t control) {
  if (tx_waiting && (control & 7) == ((tx_num + 1) & 7)) tx_waiting = false;
}

static void take_frame(uint8_t *f, size_t n) {
  uint16_t crc = 0xFFFF;
  for (size_t i = 0; i + 2 < n; i++) crc = crc16(crc, f[i]);
  if (n < 3 || crc != ((uint16_t)f[n - 2] << 8 | f[n - 1])) {
    if (link == EzspLink::Up && !rejecting) {
      rejecting = true;
      send_frame(0xA0 | rx_num, nullptr, 0);
    }
    return;
  }
  n -= 2;
  uint8_t c = f[0];
  if (c == C_RSTACK) {
    // A module that boots and is then told to reset announces itself twice.
    // Until the handshake is done, the latest announcement counts.
    if (ready) return lost("the Zigbee module restarted");
    link = EzspLink::Up;
    resync = heard = true;
    rx_num = tx_num = 0;
    tx_waiting = tx_nak = rejecting = false;
    return;
  }
  if (link != EzspLink::Up) return;
  if (c == C_ERROR) return lost("the Zigbee module reported an ASH error");
  if (!(c & 0x80)) {
    take_ack(c);
    if (((c >> 4) & 7) == rx_num) {
      rejecting = false;
      rx_num = (rx_num + 1) & 7;
      send_frame(0x80 | rx_num, nullptr, 0);
      randomize(f + 1, n - 1);
      take_ezsp(f + 1, n - 1);
    } else if (c & 0x08) {
      send_frame(0x80 | rx_num, nullptr, 0);  // a repeat of one already taken
    } else if (!rejecting) {
      rejecting = true;
      send_frame(0xA0 | rx_num, nullptr, 0);
    }
  } else if ((c & 0xE0) == 0x80) {
    take_ack(c);
  } else if ((c & 0xE0) == 0xA0) {
    take_ack(c);
    if (tx_waiting) tx_nak = true;
  }
}

static void read_uart() {
  int b;
  while ((b = efr32_read()) >= 0) {
    if (b == XON || b == XOFF) continue;
    if (b == CAN) {
      rx_len = 0;
      rx_esc = rx_skip = false;
    } else if (b == FLAG) {
      if (rx_len && !rx_skip) take_frame(rx, rx_len);
      rx_len = 0;
      rx_esc = rx_skip = false;
    } else if (b == SUB) {
      rx_skip = true;
    } else if (b == ESC) {
      rx_esc = true;
    } else {
      if (rx_esc) b ^= 0x20;
      rx_esc = false;
      if (rx_len < sizeof(rx)) rx[rx_len++] = b;
      else rx_skip = true;
    }
  }
}

static bool transact(uint8_t my_seq, bool legacy, EzspFrame &reply) {
  reply.id = 0xFFFF;
  reply.len = reply.pos = 0;
  reply.bad = false;
  want = &reply;
  want_seq = my_seq;
  want_legacy = legacy;
  got = false;
  randomize(tx, tx_len);
  tx_waiting = true;
  tx_nak = false;
  send_data(false);
  uint32_t started = millis(), sent = started;
  int tries = 1;
  while (link == EzspLink::Up && !resync && !got && millis() - started < 6000) {
    read_uart();
    if (got) break;
    if (tx_waiting && (tx_nak || millis() - sent > ACK_TIMEOUT)) {
      if (++tries > 5) break;
      tx_nak = false;
      send_data(true);
      sent = millis();
    }
    delay(1);
  }
  want = nullptr;
  if (resync) return false;  // the frame numbers start over
  tx_num = (tx_num + 1) & 7;
  tx_waiting = false;
  if (!got && link == EzspLink::Up) lost("no answer to a command");
  return got;
}

static bool handshake() {
  EzspFrame r;
  // The version command goes out once in the old frame format, then again
  // in the current one with the version the NCP named.
  uint8_t s = seq++;
  tx[0] = s;
  tx[1] = 0;
  tx[2] = 0;
  tx[3] = PROTOCOL;
  tx_len = 4;
  if (!transact(s, true, r)) return false;
  proto = r.u8();
  if (proto < PROTOCOL_MIN || proto > PROTOCOL) {
    zlog("ezsp", "EZSP version %u is not supported", proto);
    return false;
  }
  if (!ezsp_cmd(CMD_VERSION, EzspArgs().u8(proto), r)) return false;
  r.u8();
  r.u8();
  uint16_t v = r.u16();
  snprintf(stack_version, sizeof(stack_version), "%u.%u.%u.%u", v >> 12, (v >> 8) & 15, (v >> 4) & 15, v & 15);
  zlog("ezsp", "EmberZNet %s, EZSP version %u", stack_version, proto);
  return true;
}

static void send_reset() {
  reset_tries++;
  waiting_since = millis();
  // XON in case a stray XOFF paused it, CAN to drop a half-received frame.
  efr32_write(XON);
  efr32_write(CAN);
  send_frame(C_RST, nullptr, 0);
}

void ezsp_connect(bool booting) {
  while (efr32_read() >= 0) {  // what came before belongs to an older session
  }
  link = EzspLink::Resetting;
  ready = resync = heard = false;
  tx_waiting = tx_nak = rejecting = false;
  reset_tries = 0;
  waiting_since = millis();
  rx_len = 0;
  rx_esc = rx_skip = false;
  cb_head = cb_used = 0;
  proto = 0;
  stack_version[0] = 0;
  if (!booting) send_reset();
}

void ezsp_stop() {
  link = EzspLink::Off;
  cb_head = cb_used = 0;
}

void ezsp_poll() {
  if (link == EzspLink::Off || link == EzspLink::Failed) return;
  if (link == EzspLink::Resetting && millis() - waiting_since > RSTACK_TIMEOUT) {
    if (reset_tries >= 3) {
      link = EzspLink::Failed;
      return;
    }
    send_reset();
  }
  read_uart();
  if (link != EzspLink::Up || ready) return;
  for (int i = 0; i < 4 && link == EzspLink::Up && !ready; i++) {
    resync = false;
    ready = handshake();
    if (!ready && !resync) break;
  }
  if (!ready) link = EzspLink::Failed;
}

EzspLink ezsp_link() { return link; }
bool ezsp_heard() { return heard; }

bool ezsp_cmd(uint16_t id, const EzspArgs &args, EzspFrame &reply) {
  if (link != EzspLink::Up || args.bad) return false;
  uint8_t s = seq++;
  tx[0] = s;
  tx[1] = 0x00;
  tx[2] = 0x01;  // frame format 1: 16-bit ids
  tx[3] = id & 0xFF;
  tx[4] = id >> 8;
  memcpy(tx + 5, args.d, args.len);
  tx_len = args.len + 5;
  if (!transact(s, false, reply)) return false;
  if (reply.id != id) {
    zlog("ezsp", "command 0x%04X refused (%s)", id, reply.id == CMD_INVALID ? "unknown to the module" : "wrong reply");
    return false;
  }
  return true;
}

bool ezsp_next_callback(EzspFrame &cb) {
  if (!cb_used) return false;
  auto pop = []() {
    uint8_t b = cbq[cb_head];
    cb_head = (cb_head + 1) % sizeof(cbq);
    cb_used--;
    return b;
  };
  cb.at = 0;
  for (uint8_t i = 0; i < 4; i++) cb.at |= (uint32_t)pop() << 8 * i;
  cb.len = pop();
  cb.id = pop();
  cb.id |= (uint16_t)pop() << 8;
  cb.pos = 0;
  cb.bad = false;
  for (uint8_t i = 0; i < cb.len; i++) cb.d[i] = pop();
  return true;
}

static bool serving = false;
void ezsp_serve(bool on) {
  static bool scheduled = false;
  if (!scheduled) scheduled = schedule_recurrent_function_us([]() {
    if (serving) ezsp_poll();
    return true;
  }, 20000);
  serving = on;
}
void ezsp_serve_during(const std::function<void()> &work) {
  bool was = serving;
  ezsp_serve(true);
  work();
  ezsp_serve(was);
}

uint8_t ezsp_version() { return proto; }
const char *ezsp_stack_version() { return stack_version; }
uint32_t ezsp_dropped() { return cb_dropped; }
