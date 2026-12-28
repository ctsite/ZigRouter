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
uint8_t zigbee_neighbors(const ZbNeighbor *&list);
uint8_t zigbee_children(const ZbChild *&list);
uint16_t zigbee_node();
const uint8_t *zigbee_eui();

// Sends a ZDO request; the answer reaches map_zdo() in zr_map.
bool zigbee_zdo(uint16_t node, uint16_t cluster, const uint8_t *payload, uint8_t len, uint8_t *sequence);
