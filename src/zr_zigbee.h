// SPDX-License-Identifier: GPL-3.0-or-later
// The Zigbee router: brings the NCP up, joins and leaves networks, answers
// the coordinator's reads and sends it the periodic report.
#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>

// Our report travels on a cluster of our own, on endpoint 1 of the home
// automation profile. zigbee2mqtt/zigrouter.mjs decodes it: ids and types
// here must match it.
static const uint16_t ZR_CLUSTER = 0xFCA0;
static const uint16_t PROFILE_HA = 0x0104;

void zigbee_begin();
void zigbee_loop();

// Searches for 30 s and joins when exactly one network is open. A network the
// module still holds as its coordinator is left first, and is gone then.
bool zigbee_join();
bool zigbee_join_found(uint8_t index);       // picks one of the networks the scan listed
bool zigbee_leave();
void zigbee_report_soon();
bool zigbee_ping();                          // asks the parent four times; the status tells how it went
bool zigbee_online();
bool zigbee_active();                        // a ping runs, or the radio just carried a message
bool zigbee_busy();                          // scanning, joining or leaving
void zigbee_status(JsonObject o);

struct ZbNeighbor {
  uint16_t node;
  uint8_t lqi, in_cost, out_cost, age;
  uint8_t eui[8];
};
struct ZbChild {
  uint16_t node;
  uint8_t type;
  uint8_t eui[8];
};
static const uint8_t ZB_NEIGHBORS = 26;  // the most the stack keeps
uint8_t zigbee_neighbors(const ZbNeighbor *&list);
uint8_t zigbee_children(const ZbChild *&list);
bool zigbee_lists_ready();  // false while one of them is read, and until both were for the first time
uint16_t zigbee_node();
const uint8_t *zigbee_eui();
const uint8_t *zigbee_network();  // the extended PAN ID

// Sends a ZDO request; the answer reaches map_zdo() in zr_map.
bool zigbee_zdo(uint16_t node, uint16_t cluster, const uint8_t *payload, uint8_t len, uint8_t *sequence);

// Sends a message to a neighbor or a child, for zr_relay. It looks for no route,
// which would be a broadcast. relay_sent() learns from the tag what became of it.
bool zigbee_send(uint16_t node, uint16_t profile, uint16_t cluster, uint8_t endpoint, uint16_t tag, const uint8_t *m, uint8_t n);
uint32_t zigbee_unconfirmed();  // s since the coordinator last confirmed a message; the most there is for never
