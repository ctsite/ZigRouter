// SPDX-License-Identifier: GPL-3.0-or-later
// The network map: walks the mesh with ZDO Mgmt_Lqi_req, one router at a
// time, and keeps the nodes and links it hears about.
#pragma once
#include <Arduino.h>

struct MapNode {
  uint16_t node;
  uint8_t type;   // 0 coordinator, 1 router, 2 end device, 3 unknown
  uint8_t ask;    // 0 nothing to ask, 1 waiting, 2 answered, 3 no answer
  uint8_t eui[8];
};
// "from" heard "to" with this LQI; 0 when it is not known.
struct MapLink {
  uint8_t from, to, lqi;
};

bool map_start();
void map_drop();  // forgets it and gives its memory back
void map_loop();
void map_zdo(uint16_t sender, uint16_t cluster, const uint8_t *m, uint8_t n);

bool map_running();
const char *map_state();  // "idle", "running" or "done"
uint32_t map_age();       // seconds since the last answer that added something
uint8_t map_nodes(const MapNode *&list);
uint16_t map_links(const MapLink *&list);
