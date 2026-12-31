// SPDX-License-Identifier: GPL-3.0-or-later
#include "zr_zigbee.h"

#include "zr_efr32.h"
#include "zr_ezsp.h"
#include "zr_log.h"
#include "zr_map.h"
#include "zr_relay.h"
#include "zr_settings.h"
#include "zr_wifi.h"

// EZSP frame ids.
static const uint16_t CMD_ADD_ENDPOINT = 0x0002, CMD_SET_MANUFACTURER = 0x0015, CMD_NETWORK_INIT = 0x0017,
                      CMD_NETWORK_STATE = 0x0018, CB_STACK_STATUS = 0x0019, CMD_START_SCAN = 0x001A,
                      CB_NETWORK_FOUND = 0x001B, CB_SCAN_COMPLETE = 0x001C, CMD_JOIN = 0x001F, CMD_LEAVE = 0x0020,
                      CMD_GET_EUI64 = 0x0026, CMD_GET_NODE_ID = 0x0027, CMD_GET_NETWORK = 0x0028,
                      CMD_PARENT_CHILD = 0x0029, CMD_UNICAST = 0x0034, CB_MESSAGE_SENT = 0x003F,
                      CB_INCOMING = 0x0045, CMD_GET_CHILD = 0x004A, CMD_SET_CONFIG = 0x0053, CMD_SET_POLICY = 0x0055,
                      CMD_SET_SECURITY = 0x0068, CMD_GET_NEIGHBOR = 0x0079, CMD_NEIGHBOR_COUNT = 0x007A,
                      CMD_GET_ROUTE = 0x007B, CMD_SET_POWER = 0x0099, CMD_SET_VALUE = 0x00AB,
                      CMD_CLEAR_KEYS = 0x00B1, CMD_READ_COUNTERS = 0x00F1, CMD_IMPORT_TRANSIENT_KEY = 0x0111;
// sl_status_t values.
static const uint32_t ST_OK = 0x00, ST_NETWORK_UP = 0x15, ST_NETWORK_DOWN = 0x16, ST_NOT_JOINED = 0x17;

static const int8_t TX_POWER = 20;  // dBm, the most an EFR32MG21A020 has
static const uint8_t ENDPOINT = 1;
static const uint16_t DEVICE_RANGE_EXTENDER = 0x0008;
static const uint16_t APS_RETRY = 0x0040;
static const uint16_t APS_OPTIONS = APS_RETRY | 0x0100 | 0x1000;  // route and address discovery
static const uint8_t WELL_KNOWN_KEY[] = {'Z', 'i', 'g', 'B', 'e', 'e', 'A', 'l', 'l', 'i', 'a', 'n', 'c', 'e', '0', '9'};

enum class State : uint8_t { Off, Starting, NoNetwork, Scanning, Choosing, Joining, Resuming, Online, Leaving, NoAnswer };
static State state = State::Off;
static uint32_t state_at = 0;
static const char *error = "";
static uint32_t seen_resets = 0;
static uint32_t retry_at = 0;
static bool given_up = false;  // no NCP answers; still tried once a minute
static uint8_t failures = 0;
static bool hardware_reset_done = false, ever_up = false;  // since this start

struct Found {
  uint8_t channel;
  uint16_t pan;
  uint8_t ext[8];
  uint8_t update_id, lqi;
  int8_t rssi;
};
static Found found[6];
static uint8_t found_count = 0, closed_count = 0;
// One pass asks each channel once and takes about 4 s. Passes repeat, so a
// network opened while the search runs is found too.
static const uint32_t SEARCH_MS = 30000;
static uint32_t search_at = 0;
static uint8_t passes = 0;

static uint8_t eui[8];
static uint16_t node = 0xFFFE, pan = 0xFFFF;
static uint8_t ext_pan[8];
static uint8_t channel = 0;
static int8_t power = 0;

// A module that was a coordinator under other firmware still holds the network
// it formed, and starts it again. That isn't one to relay for. It stays until
// somebody asks to join another, as nothing brings it back.
static const uint8_t NODE_COORDINATOR = 1;
static bool old_network = false;
enum class After : uint8_t { Nothing, Search, SearchNow };
static After after_leaving = After::Nothing;
static const uint32_t LEFT_PAUSE = 500;  // ms from "left" to the search, for the stack to settle

// The link picture, refreshed one command per loop pass.
static ZbNeighbor neighbors[ZB_NEIGHBORS];
static ZbChild children[32];
static uint8_t neighbor_count = 0, child_count = 0;
static uint8_t step = 0, step_index = 0, step_total = 0, step_seen = 0;
static uint32_t refresh_at = 0;
static bool listed = false;  // both lists were read since it is on the network
static uint16_t next_hop = 0xFFFF, next_hop_new = 0xFFFF;
static uint8_t hop_lqi = 0;
static int8_t hop_rssi = 0;
static bool hop_rssi_known = false;

static uint8_t zcl_seq = 0, zdo_seq = 0;
static uint32_t report_due = 0, reports_ok = 0, reports_failed = 0;
static uint64_t report_ok_at = 0, coordinator_at = 0;  // micros64(): millis() wraps after 49 days
static uint8_t zcl_logged = 0;     // the first requests after joining are logged
static bool report_asked = false;  // the question that refreshes the RSSI is out
static const uint16_t TAG_REPORT = 0x01;  // the NCP returns only the low byte

// A ping is a node descriptor request, which every Zigbee device answers.
static const uint8_t PINGS = 4;
static const uint32_t PING_TIMEOUT = 3000, PING_GAP = 500;
static struct {
  bool running, waiting;
  uint8_t id;  // tells one ping from the next
  uint8_t sent, answered, sequence, lqi;
  int8_t rssi;
  uint16_t node;
  uint32_t at, shortest, longest, total;
} ping;

// The NCP relays by itself and tells the host nothing about it; only its
// counters show that messages passed. Broadcasts are left out: the
// neighbors' link status alone would count several times a minute.
static const uint32_t TRAFFIC_POLL = 300;  // ms
static const uint8_t COUNT_RX_UNICAST = 2, COUNT_TX_UNICAST = 3;
static uint16_t traffic_seen = 0;
static bool traffic_known = false, traffic = false;
static bool traffic_refused = false;  // this NCP firmware has no such command
static uint32_t traffic_at = 0;

static void enter(State s) {
  if (s != State::Online) ping.running = ping.waiting = false, ping.sent = 0;
  traffic_known = traffic = false;  // the counters start over with the NCP
  state = s;
  state_at = millis();
}

static const char *state_name() {
  if (given_up && (state == State::Off || state == State::Starting)) return "no_answer";
  switch (state) {
    case State::Off: return "off";
    case State::Starting: return "starting";
    case State::NoNetwork: return "no_network";
    case State::Scanning: return "scanning";
    case State::Choosing: return "choosing";
    case State::Joining: return "joining";
    case State::Resuming: return "resuming";
    case State::Online: return "online";
    case State::Leaving: return "leaving";
    default: return "no_answer";
  }
}

// A command whose reply starts with a 32-bit status.
static uint32_t cmd(uint16_t id, const EzspArgs &a) {
  EzspFrame r;
  if (!ezsp_cmd(id, a, r)) return 0xFFFFFFFF;
  return r.u32();
}

static void expect_ok(PGM_P what, uint32_t status) {
  if (status != ST_OK) zlog("zigbee", "%s: status 0x%X", what, (unsigned)status);
}

static void config(uint8_t id, uint16_t value) {
  char what[24];
  snprintf(what, sizeof(what), "configuration 0x%02X", id);
  expect_ok(what, cmd(CMD_SET_CONFIG, EzspArgs().u8(id).u16(value)));
}

static uint32_t set_value16(uint8_t id, uint16_t value) {
  return cmd(CMD_SET_VALUE, EzspArgs().u8(id).u8(2).u16(value));
}

// The NCP forgets all of this at every reset.
static void configure() {
  config(0x19, 2);     // trust center address cache
  config(0x12, 7680);  // indirect transmission timeout, ms
  config(0x10, 30);    // max hops
  config(0x2D, 1);     // supported networks
  config(0x0C, 2);     // stack profile: Zigbee PRO
  config(0x0D, 5);     // security level: Zigbee 3.0
  config(0x11, 32);    // end device children
  config(0x13, 8);     // end device poll timeout, 2^8 minutes
  expect_ok(PSTR("binding policy"), cmd(CMD_SET_POLICY, EzspArgs().u8(0x01).u8(0x12)));
  expect_ok(PSTR("callback policy"), cmd(CMD_SET_POLICY, EzspArgs().u8(0x04).u8(0x40)));
  EzspFrame r;
  ezsp_cmd(CMD_SET_MANUFACTURER, EzspArgs().u16(0x1049), r);  // Silicon Labs, the stack's own
  expect_ok(PSTR("endpoint"), cmd(CMD_ADD_ENDPOINT, EzspArgs()
                                                  .u8(ENDPOINT).u16(PROFILE_HA).u16(DEVICE_RANGE_EXTENDER).u8(1)
                                                  .u8(2).u8(0).u16(0x0000).u16(ZR_CLUSTER)));
  if (ezsp_cmd(CMD_GET_EUI64, EzspArgs(), r)) r.bytes(eui, 8);
}

// Returns what the module is there, 0 when it doesn't say.
static uint8_t read_network() {
  EzspFrame r;
  uint8_t type = 0;
  if (ezsp_cmd(CMD_GET_NODE_ID, EzspArgs(), r)) node = r.u16();
  if (ezsp_cmd(CMD_GET_NETWORK, EzspArgs(), r) && r.u32() == ST_OK) {
    type = r.u8();
    r.bytes(ext_pan, 8);
    pan = r.u16();
    power = r.i8();
    channel = r.u8();
  }
  return type;
}

static void no_network(const char *why);

static void went_online() {
  expect_ok(PSTR("transmit power"), cmd(CMD_SET_POWER, EzspArgs().u8((uint8_t)TX_POWER)));
  const uint8_t type = read_network();
  if (type == NODE_COORDINATOR) {
    if (!old_network) zlog("zigbee", "the module holds a network it is the coordinator of, channel %u", channel);
    no_network("was_coordinator");
    old_network = true;
    return;
  }
  if (type) relay_joined(ext_pan);
  if (state != State::Online) {
    enter(State::Online);
    error = "";
    step = 0;
    listed = false;
    refresh_at = millis() + 1000;
    report_due = millis() + 15000;  // after the neighbors have been heard
    report_asked = false;
    hop_rssi_known = false;
    zlog("zigbee", "on the network, channel %u, %d dBm", channel, power);
  }
}

static void no_network(const char *why) {
  old_network = false;
  after_leaving = After::Nothing;
  node = 0xFFFE;
  reports_ok = reports_failed = 0;  // they told of the network that is gone
  neighbor_count = child_count = 0;
  next_hop = 0xFFFF;
  error = why;
  enter(State::NoNetwork);
}

static void start_network() {
  traffic_refused = old_network = false;
  after_leaving = After::Nothing;
  configure();
  uint32_t s = cmd(CMD_NETWORK_INIT, EzspArgs().u16(0));
  if (s == ST_NOT_JOINED) {
    zlog("zigbee", "not joined to a network");
    no_network("");
  } else if (s == ST_OK) {
    if (state != State::Online) enter(State::Resuming);
  } else {
    zlog("zigbee", "network start failed: status 0x%X", (unsigned)s);
    no_network("start_failed");
  }
}

static void join_network(const Found &f) {
  // Joins with the well-known link key, as every Zigbee 3.0 device without
  // an install code does; the network key arrives encrypted with it.
  uint32_t s = cmd(CMD_SET_SECURITY, EzspArgs()
                                         .u16(0x0004 | 0x0100 | 0x0800 | 0x1000)
                                         .bytes(WELL_KNOWN_KEY, 16).fill(0, 16).u8(0).fill(0, 8));
  expect_ok(PSTR("security state"), s);
  if (s == ST_OK) expect_ok(PSTR("security options"), s = set_value16(0x0A, 0x0010 | 0x0020));
  if (s == ST_OK) {
    expect_ok(PSTR("key table"), cmd(CMD_CLEAR_KEYS, EzspArgs()));
    expect_ok(PSTR("transient key"), s = cmd(CMD_IMPORT_TRANSIENT_KEY, EzspArgs().fill(0, 8).bytes(WELL_KNOWN_KEY, 16)));
  }
  if (s == ST_OK) {
    s = cmd(CMD_JOIN, EzspArgs()
                          .u8(2)  // router
                          .bytes(f.ext, 8).u16(f.pan).u8((uint8_t)TX_POWER).u8(f.channel)
                          .u8(0).u16(0).u8(f.update_id).u32(0x07FFF800));
    expect_ok(PSTR("join"), s);
  }
  if (s != ST_OK) return no_network("join_failed");
  zlog("zigbee", "joining on channel %u", f.channel);
  zcl_logged = 0;
  enter(State::Joining);
}

// A coordinator can remove the router or make it rejoin at any time. The
// stack status arrives while that is still going on, so what counts is the
// network state, asked again until it settles.
static void check_network() {
  EzspFrame r;
  if (!ezsp_cmd(CMD_NETWORK_STATE, EzspArgs(), r)) return;
  uint8_t net = r.u8();
  if (net == 0) {
    zlog("zigbee", "removed from the network");
    relay_key(nullptr, 0);  // the bridge has dropped its own, and may be unable to say so
    no_network("removed");
  } else if (net == 2) {
    if (state == State::Online) read_network();  // a channel, PAN or address change
    else went_online();
  } else {
    if (state == State::Online) zlog("zigbee", "off the network for now, state %u", net);
    enter(State::Resuming);
  }
}

static void on_stack_status(uint32_t s) {
  if (s == ST_NETWORK_UP) {
    if (state == State::Leaving) return;
    went_online();
  } else if (s == ST_NETWORK_DOWN && state == State::Leaving) {
    zlog("zigbee", "left the network");
    if (after_leaving == After::Nothing) return no_network("");
    after_leaving = After::SearchNow;
    enter(State::Leaving);
  } else if (state == State::Joining) {
    zlog("zigbee", "join failed: status 0x%X", (unsigned)s);
    no_network("join_failed");
  } else if (state == State::Online || state == State::Resuming) {
    zlog("zigbee", "stack status 0x%X", (unsigned)s);
    check_network();
  }
}

static void on_network_found(EzspFrame &f) {
  Found n;
  n.channel = f.u8();
  n.pan = f.u16();
  f.bytes(n.ext, 8);
  bool open = f.u8();
  uint8_t profile = f.u8();
  n.update_id = f.u8();
  n.lqi = f.u8();
  n.rssi = f.i8();
  if (f.bad || profile != 2) return;
  if (!open) {
    if (closed_count < 255) closed_count++;
    return;
  }
  for (uint8_t i = 0; i < found_count; i++) {
    if (memcmp(found[i].ext, n.ext, 8)) continue;
    if (n.lqi > found[i].lqi) found[i] = n;
    return;
  }
  if (found_count < sizeof(found) / sizeof(found[0])) found[found_count++] = n;
}

static bool start_pass() {
  uint32_t s = cmd(CMD_START_SCAN, EzspArgs().u8(1).u32(0x07FFF800).u8(4));
  expect_ok(PSTR("scan"), s);
  if (s != ST_OK) {
    no_network("scan_failed");
    return false;
  }
  passes++;
  enter(State::Scanning);
  return true;
}

static void on_scan_complete(EzspFrame &f) {
  f.u8();  // channel
  uint32_t s = f.u32();
  if (state != State::Scanning || s != ST_OK) return;
  if (!found_count && millis() - search_at < SEARCH_MS) {
    start_pass();
    return;
  }
  zlog("zigbee", "search: %u open, %u closed beacons in %u passes, %u s", found_count, closed_count, passes,
       (unsigned)((millis() - search_at) / 1000));
  if (!found_count) return no_network(closed_count ? "not_open" : "no_network_found");
  if (found_count == 1) return join_network(found[0]);
  enter(State::Choosing);
}

// ---------- ZCL ----------

struct ZclOut {
  uint8_t len = 0;
  bool full = false;
  uint8_t d[76];
  ZclOut &u8(uint8_t v) {
    if (len < sizeof(d)) d[len++] = v;
    else full = true;
    return *this;
  }
  ZclOut &u16(uint16_t v) { return u8(v & 0xFF).u8(v >> 8); }
  ZclOut &u32(uint32_t v) { return u16(v & 0xFFFF).u16(v >> 16); }
  ZclOut &str(const char *s) {
    size_t n = strlen(s);
    if (n > 32) n = 32;
    u8(0x42).u8(n);
    while (n--) u8(*s++);
    return *this;
  }
};

// Appends an attribute's type and value. False when there is no such attribute.
static bool put_attribute(uint16_t cluster, uint16_t attr, ZclOut &o) {
  if (attr == 0xFFFD) {
    o.u8(0x21).u16(cluster == 0x0000 ? 3 : 1);  // cluster revision
    return true;
  }
  if (cluster == 0x0000) {
    switch (attr) {
      case 0x0000: o.u8(0x20).u8(8); return true;                      // ZCL version
      case 0x0001: o.u8(0x20).u8(1); return true;                      // application version
      case 0x0002: o.u8(0x20).u8(atoi(ezsp_stack_version())); return true;  // stack version
      case 0x0003: o.u8(0x20).u8(1); return true;                      // hardware version
      case 0x0004: o.str("ZigRouter"); return true;                    // manufacturer
      case 0x0005: o.str("ZBBridge"); return true;                     // model
      case 0x0006: o.str(ZR_DATE); return true;                        // date code
      case 0x0007: o.u8(0x30).u8(1); return true;                      // power source: mains
      case 0x4000: o.str(ZR_VERSION); return true;                     // software build
    }
  } else if (cluster == ZR_CLUSTER) {
    switch (attr) {
      case 0x0000: o.u8(0x23).u32(micros64() / 1000000); return true;  // millis() wraps after 49 days
      case 0x0001: o.u8(0x21).u16(next_hop); return true;
      case 0x0002: o.u8(0x20).u8(hop_lqi); return true;
      case 0x0003: o.u8(0x28).u8((uint8_t)hop_rssi); return true;
      case 0x0004: o.u8(0x20).u8(child_count); return true;
      case 0x0005: o.u8(0x20).u8(neighbor_count); return true;
      case 0x0006: o.str(ZR_VERSION); return true;
      case 0x0007: o.str(ezsp_stack_version()); return true;
      case 0x0008: o.str(wifi_hostname().c_str()); return true;
      case 0x0009: o.u8(0x23).u32(wifi_address()); return true;
      case 0x000A: o.u8(0x20).u8(settings_relay_on() ? RELAY_VERSION : 0); return true;
    }
  }
  return false;
}

static bool unicast(uint16_t dest, uint16_t profile, uint16_t cluster, uint8_t src_ep, uint8_t dst_ep, uint16_t tag,
                    const uint8_t *p, uint8_t n, uint16_t options = APS_OPTIONS) {
  uint32_t s = cmd(CMD_UNICAST, EzspArgs()
                                    .u8(0).u16(dest)
                                    .u16(profile).u16(cluster).u8(src_ep).u8(dst_ep).u16(options).u16(0).u8(0)
                                    .u16(tag).u8(n).bytes(p, n));
  if (s != ST_OK) zlog("zigbee", "message to 0x%04X not sent: status 0x%X", dest, (unsigned)s);
  return s == ST_OK;
}

static void on_zcl(uint32_t came_at, uint16_t sender, uint16_t cluster, uint8_t src_ep, uint8_t lqi, const uint8_t *m, uint8_t n) {
  if (n < 3) return;
  uint8_t fc = m[0];
  bool vendor = fc & 0x04, server = fc & 0x08;
  if (vendor && n < 5) return;
  uint8_t at = vendor ? 3 : 1;
  uint8_t tsn = m[at], command = m[at + 1];
  const uint8_t *p = m + at + 2;
  uint8_t left = n - at - 2;
  bool general = (fc & 3) == 0;
  if (sender != 0x0000 && (server || (cluster != 0x0000 && cluster != ZR_CLUSTER)) &&
      relay_heard(came_at, sender, PROFILE_HA, cluster, src_ep, lqi, m, n)) {
    // A device's own word, for the bridge. If it wants to know that it arrived, it asks this unit.
    if ((fc & 0x10) || (general && command != 0x0A)) return;
    ZclOut o;
    o.u8((server ? 0x10 : 0x18) | (vendor ? 0x04 : 0));
    if (vendor) o.u8(m[1]).u8(m[2]);
    o.u8(tsn).u8(0x0B).u8(command).u8(0x00);
    unicast(sender, PROFILE_HA, cluster, ENDPOINT, src_ep, 0, o.d, o.len, APS_RETRY);
    return;
  }
  if (server) return;
  if (zcl_logged < 20) {
    zcl_logged++;
    zlog("zigbee", "0x%04X asks: cluster 0x%04X, %s command 0x%02X, %u bytes", sender, cluster,
         general ? "general" : "cluster", command, left);
  }
  if (general && (command == 0x01 || command == 0x04 || command == 0x07 || command == 0x0A || command == 0x0B)) return;

  ZclOut o;
  auto head = [&](uint8_t cmd_id) {
    o.u8(0x18 | (vendor ? 0x04 : 0));
    if (vendor) o.u8(m[1]).u8(m[2]);
    o.u8(tsn).u8(cmd_id);
  };
  if (general && command == 0x00) {  // read attributes
    head(0x01);
    for (; left >= 2; p += 2, left -= 2) {
      uint16_t attr = p[0] | (uint16_t)p[1] << 8;
      uint8_t mark = o.len;
      o.u16(attr).u8(0x00);
      if (vendor || !put_attribute(cluster, attr, o)) {
        o.len = mark;
        o.u16(attr).u8(0x86);  // unsupported attribute
      }
      if (o.full) {
        o.len = mark;
        break;
      }
    }
  } else if (general && (command == 0x02 || command == 0x03)) {  // write
    head(0x04);
    o.u8(0x88);  // read only
    if (left >= 2) o.u8(p[0]).u8(p[1]);
  } else if (!general && !vendor && cluster == ZR_CLUSTER && command == 0x00) {
    // Only the coordinator may have commands sent.
    uint8_t status = sender == 0x0000 ? relay_key(p, left) : 0x7E;
    if ((fc & 0x10) && !status) return;
    head(0x0B);
    o.u8(command).u8(status);
  } else {
    if (fc & 0x10) return;
    head(0x0B);
    o.u8(command).u8(general ? 0x82 : 0x81);  // unsupported command
  }
  unicast(sender, PROFILE_HA, cluster, ENDPOINT, src_ep, 0, o.d, o.len);
}

// The hostname goes in a message of its own: a long one doesn't fit beside the
// rest. A bridge that is linked over Wi-Fi gets the address with it.
static uint32_t address_told = 0;
static void send_name() {
  ZclOut name;
  name.u8(0x18).u8(zcl_seq++).u8(0x0A).u16(0x0008);
  put_attribute(ZR_CLUSTER, 0x0008, name);
  if (relay_ready()) {
    name.u16(0x0009);
    put_attribute(ZR_CLUSTER, 0x0009, name);
    address_told = wifi_address();
  }
  unicast(0x0000, PROFILE_HA, ZR_CLUSTER, ENDPOINT, 1, 0, name.d, name.len);
}

static void put_report(ZclOut &o) {
  o.u8(0x18).u8(zcl_seq++).u8(0x0A);
  for (uint16_t a = 0; a <= 7; a++) {
    if (a == 1 && next_hop == 0xFFFF) continue;
    if (a == 2 && next_hop == 0xFFFF) continue;
    if (a == 3 && !hop_rssi_known) continue;
    o.u16(a);
    put_attribute(ZR_CLUSTER, a, o);
  }
}

static void send_report() {
  ZclOut o;
  put_report(o);
  if (!unicast(0x0000, PROFILE_HA, ZR_CLUSTER, ENDPOINT, 1, TAG_REPORT, o.d, o.len)) {
    reports_failed++;
    return;
  }
  send_name();
}

static bool ping_answer(uint16_t sender, uint16_t cluster, const uint8_t *m, uint8_t n, uint8_t lqi, int8_t rssi) {
  if (!ping.waiting || cluster != 0x8002 || sender != ping.node || !n || m[0] != ping.sequence) return false;
  uint32_t took = millis() - ping.at;
  ping.waiting = false;
  if (!ping.answered || took < ping.shortest) ping.shortest = took;
  if (!ping.answered || took > ping.longest) ping.longest = took;
  ping.total += took;
  ping.answered++;
  ping.lqi = lqi;
  ping.rssi = rssi;
  return true;
}

static void on_incoming(EzspFrame &f) {
  uint8_t type = f.u8();
  uint16_t profile = f.u16(), cluster = f.u16();
  uint8_t src_ep = f.u8(), dst_ep = f.u8();
  f.u16();  // options
  f.u16();  // group
  f.u8();   // sequence
  uint16_t sender = f.u16();
  uint8_t skip[8];
  f.bytes(skip, 8);
  f.u8();
  f.u8();
  uint8_t lqi = f.u8();  // of the last hop, this once; the neighbor table has the average
  int8_t rssi = f.i8();
  f.u32();
  uint8_t n = f.u8();
  if (f.bad || n > f.left()) return;
  const uint8_t *m = f.d + f.pos;
  if (sender == 0x0000) {
    hop_rssi = rssi;
    hop_rssi_known = true;
  }
  if (profile == 0x0000) {
    if (cluster == 0x8021 || cluster == 0x8022 || cluster == 0x8033) relay_heard(f.at, sender, 0x0000, cluster, 0, lqi, m, n);
    else if (!ping_answer(sender, cluster, m, n, lqi, rssi)) map_zdo(sender, cluster, m, n);
  } else if (type == 0 && dst_ep == ENDPOINT) on_zcl(f.at, sender, cluster, src_ep, lqi, m, n);
}

static void on_message_sent(EzspFrame &f) {
  uint32_t s = f.u32();
  f.u8();
  uint16_t dest = f.u16();
  f.u16();
  uint16_t cluster = f.u16();
  for (int i = 0; i < 7; i++) f.u8();
  uint16_t tag = f.u16();
  if (f.bad || relay_sent(tag, s == ST_OK)) return;
  if (dest == 0x0000 && s == ST_OK) coordinator_at = micros64();
  if (tag != TAG_REPORT) {
    // The map asks many routers, some of them long gone: its failures are normal.
    if (s != ST_OK && cluster != 0x0031)
      zlog("zigbee", "message to 0x%04X, cluster 0x%04X not delivered: status 0x%X", dest, cluster, (unsigned)s);
    return;
  }
  if (s == ST_OK) {
    reports_ok++;
    report_ok_at = micros64();
  } else {
    reports_failed++;
    zlog("zigbee", "report not delivered: status 0x%X", (unsigned)s);
    ZclOut o;  // the bridge gets it the other way
    put_report(o);
    relay_heard(millis(), node, PROFILE_HA, ZR_CLUSTER, ENDPOINT, 0, o.d, o.len);
  }
}

// ---------- the link picture ----------

static void refresh_step() {
  EzspFrame r;
  switch (step) {
    case 0:
      step_index = step_seen = 0;
      next_hop_new = 0xFFFF;
      step_total = ezsp_cmd(CMD_NEIGHBOR_COUNT, EzspArgs(), r) ? r.u8() : 0;
      if (step_total > ZB_NEIGHBORS) step_total = ZB_NEIGHBORS;
      step = 1;
      break;
    case 1:
      if (step_index >= step_total) {
        neighbor_count = step_seen;
        step_index = step_seen = 0;
        step_total = ezsp_cmd(CMD_PARENT_CHILD, EzspArgs(), r) ? r.u8() : 0;
        if (step_total > 32) step_total = 32;
        step = 2;
        break;
      }
      if (ezsp_cmd(CMD_GET_NEIGHBOR, EzspArgs().u8(step_index++), r) && r.u32() == ST_OK) {
        ZbNeighbor &n = neighbors[step_seen];
        n.node = r.u16();
        n.lqi = r.u8();
        n.in_cost = r.u8();
        n.out_cost = r.u8();
        n.age = r.u8();
        r.bytes(n.eui, 8);
        if (!r.bad) step_seen++;
      }
      break;
    case 2:
      if (step_seen >= step_total || step_index >= 32) {
        child_count = step_seen;
        listed = true;
        step_index = 0;
        step = 3;
        break;
      }
      if (ezsp_cmd(CMD_GET_CHILD, EzspArgs().u8(step_index++), r) && r.u32() == ST_OK) {
        ZbChild &c = children[step_seen];
        r.bytes(c.eui, 8);
        c.type = r.u8();
        c.node = r.u16();
        if (!r.bad) step_seen++;
      }
      break;
    default: {
      bool more = ezsp_cmd(CMD_GET_ROUTE, EzspArgs().u8(step_index++), r) && r.u32() == ST_OK;
      if (more) {
        uint16_t dest = r.u16(), hop = r.u16();
        if (dest == 0x0000 && r.u8() == 0) {
          next_hop_new = hop;
          more = false;
        }
      }
      if (more && step_index < 64) break;
      uint8_t lqi = 0;
      for (uint8_t i = 0; i < neighbor_count; i++) {
        // Without a route entry, a coordinator in range is reached directly.
        if (next_hop_new == 0xFFFF && neighbors[i].node == 0x0000) next_hop_new = 0x0000;
        if (neighbors[i].node == next_hop_new) lqi = neighbors[i].lqi;
      }
      next_hop = next_hop_new;
      hop_lqi = lqi;
      step = 0;
      refresh_at = millis() + 20000;
    }
  }
}

bool zigbee_zdo(uint16_t dest, uint16_t cluster, const uint8_t *payload, uint8_t len, uint8_t *sequence) {
  uint8_t m[16];
  if (state != State::Online || len > sizeof(m) - 1) return false;
  m[0] = zdo_seq = (zdo_seq + 1) & 0x7F;  // the stack uses the upper half
  memcpy(m + 1, payload, len);
  if (sequence) *sequence = m[0];
  return unicast(dest, 0x0000, cluster, 0, 0, 0, m, len + 1);
}

bool zigbee_send(uint16_t dest, uint16_t profile, uint16_t cluster, uint8_t endpoint, uint16_t tag, const uint8_t *m, uint8_t n) {
  return state == State::Online && unicast(dest, profile, cluster, profile ? ENDPOINT : 0, endpoint, tag, m, n, APS_RETRY);
}
uint32_t zigbee_unconfirmed() { return coordinator_at ? (micros64() - coordinator_at) / 1000000 : UINT32_MAX; }

static void ping_loop() {
  if (!ping.running) return;
  uint32_t since = millis() - ping.at;
  if (ping.waiting && since >= PING_TIMEOUT) ping.waiting = false;
  if (ping.waiting || (ping.sent && since < PING_GAP)) return;
  if (ping.sent == PINGS) {
    ping.running = false;
    if (ping.answered)
      zlog("zigbee", "ping 0x%04X: %u of %u answered, %u ms on average", ping.node, ping.answered, PINGS,
           (unsigned)(ping.total / ping.answered));
    else zlog("zigbee", "ping 0x%04X: no answer", ping.node);
    return;
  }
  uint8_t who[2] = {(uint8_t)(ping.node & 0xFF), (uint8_t)(ping.node >> 8)};
  ping.sent++;
  ping.at = millis();
  ping.waiting = zigbee_zdo(ping.node, 0x0002, who, 2, &ping.sequence);
}

static void traffic_loop() {
  if (traffic_refused || millis() - traffic_at < TRAFFIC_POLL) return;
  EzspFrame r;
  bool read = ezsp_cmd(CMD_READ_COUNTERS, EzspArgs(), r);
  traffic_at = millis();
  uint16_t sum = 0;  // wraps like the counters do
  for (uint8_t i = 0; i <= COUNT_TX_UNICAST; i++) {
    uint16_t v = r.u16();
    if (i == COUNT_RX_UNICAST || i == COUNT_TX_UNICAST) sum += v;
  }
  if (!read || r.bad) {
    traffic_known = traffic = false;
    traffic_refused = ezsp_link() == EzspLink::Up;
    return;
  }
  traffic = traffic_known && sum != traffic_seen;
  traffic_seen = sum;
  traffic_known = true;
}

static void online_loop() {
  traffic_loop();
  if (ezsp_link() != EzspLink::Up) return;
  ping_loop();
  uint32_t now = millis();
  if (!step && (int32_t)(now - refresh_at) >= 0) {
    check_network();
    if (state != State::Online) return;
  }
  if (step || (int32_t)(now - refresh_at) >= 0) refresh_step();
  // Another address is told at once, but only once: the next report has it, too.
  // And once more when the bridge falls silent: it looks for this unit less and
  // less often, but at once when it hears from it.
  if (relay_ready() && wifi_address() && (wifi_address() != address_told || relay_lost())) send_name();
  if ((int32_t)(now - report_due) < 0) return;
  if (!report_asked) {
    // Any answer from the coordinator brings a fresh RSSI for the report.
    uint8_t who[2] = {0, 0};
    zigbee_zdo(0x0000, 0x0002, who, 2, nullptr);  // node descriptor request
    report_asked = true;
    report_due = now + 2000;
  } else {
    send_report();
    report_asked = false;
    report_due = now + settings_report_interval() * 1000 - 2000;
  }
}

// ---------- outside ----------

void zigbee_begin() {
  seen_resets = efr32_resets();
  retry_at = millis();
}

void zigbee_loop() {
  uint32_t now = millis();
  if (!efr32_uart_free()) {
    if (state != State::Off) {
      ezsp_stop();
      enter(State::Off);
    }
    retry_at = now;
    return;
  }
  if (efr32_resets() != seen_resets) {
    seen_resets = efr32_resets();
    ezsp_connect(true);
    enter(State::Starting);
  } else if (state == State::Off || state == State::NoAnswer) {
    if ((int32_t)(now - retry_at) < 0) return;
    ezsp_connect(false);
    enter(State::Starting);
  }
  ezsp_poll();
  if (ezsp_link() == EzspLink::Failed) {
    if (failures < 255) failures++;
    bool silent = !ezsp_heard();
    ezsp_stop();
    if (silent && !hardware_reset_done) {
      // Firmware that never spoke EZSP may be a router of its own: one
      // hardware reset is worth trying, more would keep it off its mesh.
      hardware_reset_done = true;
      zlog("zigbee", "no answer; resetting the module");
      efr32_reset();
      enter(State::Off);
      return;
    }
    bool quick = ever_up && failures < 5;
    if (!quick && !given_up) {
      zlog("zigbee", "the module doesn't answer as an NCP");
      given_up = true;
      error = "";
      node = 0xFFFE;
    }
    enter(quick ? State::Off : State::NoAnswer);
    retry_at = millis() + (quick ? 1000 : 60000);
    return;
  }
  if (ezsp_link() != EzspLink::Up) return;
  if (state == State::Starting) {
    failures = 0;
    ever_up = true;
    hardware_reset_done = given_up = false;
    error = "";
    start_network();
  }
  EzspFrame f;
  for (int i = 0; i < 4 && ezsp_next_callback(f); i++) {
    switch (f.id) {
      case CB_STACK_STATUS: on_stack_status(f.u32()); break;
      case CB_NETWORK_FOUND: if (state == State::Scanning) on_network_found(f); break;
      case CB_SCAN_COMPLETE: on_scan_complete(f); break;
      case CB_INCOMING: if (!old_network) on_incoming(f); break;
      case CB_MESSAGE_SENT: on_message_sent(f); break;
    }
  }
  now = millis();  // the state may have changed since, and must not lie ahead
  if (state == State::Scanning && now - state_at > 20000) no_network("scan_failed");
  if (state == State::Joining && now - state_at > 30000) no_network("join_failed");
  if (state == State::Choosing && now - state_at > 180000) no_network("");
  if (state == State::Leaving && after_leaving == After::SearchNow) {
    if (now - state_at < LEFT_PAUSE) return;
    no_network("");
    zigbee_join();
    return;
  }
  if (state == State::Leaving && now - state_at > 10000) start_network();
  if (state == State::Resuming && now - state_at > 2000) check_network();
  if (state == State::Online) online_loop();
}

static bool leave() {
  uint32_t s = cmd(CMD_LEAVE, EzspArgs().u8(0));
  expect_ok(PSTR("leave"), s);
  if (s != ST_OK) return false;
  enter(State::Leaving);
  return true;
}

bool zigbee_join() {
  if (state != State::NoNetwork && state != State::Choosing) return false;
  if (old_network) {
    if (!leave()) return false;
    after_leaving = After::Search;
    error = "";
    return true;
  }
  found_count = closed_count = passes = 0;
  error = "";
  search_at = millis();
  return start_pass();
}

bool zigbee_join_found(uint8_t index) {
  if (state != State::Choosing || index >= found_count) return false;
  join_network(found[index]);
  return true;
}

bool zigbee_leave() {
  return (state == State::Online || state == State::Resuming) && leave();
}

void zigbee_report_soon() {
  if (state == State::Online && !report_asked) report_due = millis();
}

bool zigbee_ping() {
  if (state != State::Online || ping.running) return false;
  uint8_t id = ping.id + 1;
  ping = {};
  ping.id = id;
  // Right after joining no route is known yet: the coordinator is the end of every one.
  ping.node = next_hop == 0xFFFF ? 0x0000 : next_hop;
  ping.running = true;
  return true;
}

bool zigbee_online() { return state == State::Online; }
bool zigbee_active() { return state == State::Online && (ping.running || traffic); }
bool zigbee_busy() { return state == State::Scanning || state == State::Joining || state == State::Leaving; }
uint16_t zigbee_node() { return node; }
const uint8_t *zigbee_eui() { return eui; }
const uint8_t *zigbee_network() { return ext_pan; }

// None while the table is read anew.
uint8_t zigbee_neighbors(const ZbNeighbor *&list) {
  list = neighbors;
  return step == 1 ? 0 : neighbor_count;  // half replaced while step 1 runs
}
uint8_t zigbee_children(const ZbChild *&list) {
  list = children;
  return step == 2 ? 0 : child_count;
}
bool zigbee_lists_ready() { return state != State::Online || (listed && step != 1 && step != 2); }

void zigbee_status(JsonObject o) {
  bool up = ezsp_link() == EzspLink::Up;
  o["state"] = state_name();
  o["error"] = error;
  o["stack"] = ezsp_stack_version();
  o["ezsp"] = ezsp_version();
  uint32_t searched = state == State::Scanning ? millis() - search_at : 0;
  o["search_left"] = searched < SEARCH_MS ? (SEARCH_MS - searched + 999) / 1000 : 0;  // the whole time when idle
  if (state == State::Choosing) {
    JsonArray a = o["networks"].to<JsonArray>();
    for (uint8_t i = 0; i < found_count; i++) {
      JsonObject n = a.add<JsonObject>();
      n["channel"] = found[i].channel;
      n["pan"] = found[i].pan;
      n["lqi"] = found[i].lqi;
    }
  }
  if (up) {
    char hex[17];
    for (int i = 0; i < 8; i++) snprintf(hex + i * 2, 3, "%02x", eui[7 - i]);
    o["eui64"] = hex;
  }
  if (state != State::Online) return;
  o["node"] = node;
  o["pan"] = pan;
  o["channel"] = channel;
  o["power"] = power;
  o["neighbors"] = neighbor_count;
  o["children"] = child_count;
  if (next_hop != 0xFFFF) {
    JsonObject h = o["next_hop"].to<JsonObject>();
    h["node"] = next_hop;
    h["lqi"] = hop_lqi;
    if (hop_rssi_known) h["rssi"] = hop_rssi;
  }
  if (ping.running || ping.sent) {
    JsonObject p = o["ping"].to<JsonObject>();
    p["id"] = ping.id;
    p["running"] = ping.running;
    p["node"] = ping.node;
    p["sent"] = ping.sent;
    p["of"] = PINGS;
    p["ok"] = ping.answered;
    if (ping.answered) {
      p["min"] = ping.shortest;
      p["avg"] = ping.total / ping.answered;
      p["max"] = ping.longest;
      p["lqi"] = ping.lqi;
      p["rssi"] = ping.rssi;
    }
  }
  JsonObject r = o["reports"].to<JsonObject>();
  r["ok"] = reports_ok;
  r["failed"] = reports_failed;
  if (reports_ok) r["last_ago"] = (uint32_t)((micros64() - report_ok_at) / 1000000);
}
