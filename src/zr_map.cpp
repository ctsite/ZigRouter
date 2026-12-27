// SPDX-License-Identifier: GPL-3.0-or-later
#include "zr_map.h"

#include <cstdlib>

#include "zr_log.h"
#include "zr_zigbee.h"

static const uint8_t MAX_NODES = 120;
static const uint16_t MAX_LINKS = 500;
static const uint16_t LQI_REQUEST = 0x0031, LQI_RESPONSE = 0x8031;
static const uint32_t ANSWER_TIMEOUT = 4000;

static MapNode *nodes = nullptr;
static MapLink *links = nullptr;
static uint8_t node_count = 0;
static uint16_t link_count = 0;
static bool running = false, have = false;
static uint64_t updated_at = 0;  // micros64(): millis() wraps after 49 days

static uint8_t asking = 0;         // the node being asked
static uint8_t start_index = 0, sequence = 0, tries = 0;
static bool waiting = false;
static uint32_t asked_at = 0;

static int find_or_add(uint16_t node, uint8_t type, const uint8_t *eui) {
  for (uint8_t i = 0; i < node_count; i++) {
    if (nodes[i].node != node) continue;
    if (nodes[i].type == 3 && type != 3) nodes[i].type = type;
    if (eui && nodes[i].type != 2 && nodes[i].ask == 0) nodes[i].ask = 1;
    if (eui) memcpy(nodes[i].eui, eui, 8);
    return i;
  }
  if (node_count >= MAX_NODES) return -1;
  MapNode &n = nodes[node_count];
  n.node = node;
  n.type = type;
  n.ask = type <= 1 ? 1 : 0;
  if (eui) memcpy(n.eui, eui, 8);
  else memset(n.eui, 0, 8);
  return node_count++;
}

static void add_link(uint8_t from, uint8_t to, uint8_t lqi) {
  if (link_count < MAX_LINKS && from != to) links[link_count++] = {from, to, lqi};
}

// Room for a whole mesh while it is being drawn, and afterwards only for what
// was found: the rest is close to 3 KB that an update may need.
static bool make_room(size_t for_nodes, size_t for_links) {
  void *n = realloc(nodes, for_nodes * sizeof(MapNode));
  if (n) nodes = (MapNode *)n;
  void *l = realloc(links, for_links * sizeof(MapLink));
  if (l) links = (MapLink *)l;
  return n && l;
}

void map_drop() {
  free(nodes);
  free(links);
  nodes = nullptr;
  links = nullptr;
  node_count = link_count = 0;
  running = have = false;
}

static void finish() {
  running = false;
  make_room(node_count, link_count ? link_count : 1);
}

bool map_start() {
  if (!zigbee_online()) return false;
  if (running) return true;
  if (!make_room(MAX_NODES, MAX_LINKS)) {
    zlog("map", "not enough memory");
    have ? finish() : map_drop();
    return false;
  }
  node_count = 0;
  link_count = 0;
  int self = find_or_add(zigbee_node(), 1, zigbee_eui());
  nodes[self].ask = 2;  // its tables are read directly
  find_or_add(0x0000, 0, nullptr);
  const ZbNeighbor *nb;
  uint8_t n = zigbee_neighbors(nb);
  for (uint8_t i = 0; i < n; i++) {
    int at = find_or_add(nb[i].node, nb[i].node ? 1 : 0, nb[i].eui);
    if (at >= 0) add_link(self, at, nb[i].lqi);
  }
  const ZbChild *ch;
  n = zigbee_children(ch);
  for (uint8_t i = 0; i < n; i++) {
    int at = find_or_add(ch[i].node, 2, ch[i].eui);
    if (at >= 0) add_link(self, at, 0);
  }
  running = have = true;
  waiting = false;
  asking = 0;
  start_index = tries = 0;
  updated_at = micros64();
  zlog("map", "started with %u nodes", node_count);
  return true;
}

static void next_node() {
  waiting = false;
  start_index = tries = 0;
}

void map_loop() {
  // A map is of the network it was drawn in: after leaving it is of no use.
  if (have && zigbee_node() == 0xFFFE) map_drop();
  if (!running) return;
  if (!zigbee_online()) return finish();
  if (waiting) {
    if (millis() - asked_at < ANSWER_TIMEOUT) return;
    waiting = false;
    if (++tries >= 2) {
      // Keeps what an earlier page of its table already gave.
      nodes[asking].ask = start_index ? 2 : 3;
      next_node();
    }
    return;
  }
  for (asking = 0; asking < node_count && nodes[asking].ask != 1; asking++) {
  }
  if (asking >= node_count) {
    finish();
    updated_at = micros64();
    zlog("map", "done: %u nodes, %u links", node_count, link_count);
    return;
  }
  asked_at = millis();
  waiting = true;
  zigbee_zdo(nodes[asking].node, LQI_REQUEST, &start_index, 1, &sequence);
}

void map_zdo(uint16_t sender, uint16_t cluster, const uint8_t *m, uint8_t n) {
  if (!running || !waiting || cluster != LQI_RESPONSE || n < 2) return;
  if (sender != nodes[asking].node || m[0] != sequence) return;
  if (m[1] != 0 || n < 5) {
    nodes[asking].ask = 3;
    return next_node();
  }
  uint8_t total = m[2], start = m[3], count = m[4];
  const uint8_t *e = m + 5;
  uint8_t from = asking;
  for (uint8_t i = 0; i < count && 5 + (i + 1) * 22 <= n; i++, e += 22) {
    uint16_t node = e[16] | (uint16_t)e[17] << 8;
    uint8_t type = e[18] & 3, relation = (e[18] >> 4) & 7, lqi = e[21];
    if (relation == 4 || node >= 0xFFF8) continue;  // a previous child, or no address
    int at = find_or_add(node, type, e + 8);
    if (at >= 0) add_link(from, at, lqi);
  }
  updated_at = micros64();
  waiting = false;
  tries = 0;
  if (count && start + count < total) {
    start_index = start + count;
  } else {
    nodes[asking].ask = 2;
    next_node();
  }
}

bool map_running() { return running; }
const char *map_state() { return running ? "running" : have ? "done" : "idle"; }
uint32_t map_age() { return (micros64() - updated_at) / 1000000; }
uint8_t map_nodes(const MapNode *&list) {
  list = nodes;
  return node_count;
}
uint16_t map_links(const MapLink *&list) {
  list = links;
  return link_count;
}
