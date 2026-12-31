// SPDX-License-Identifier: GPL-3.0-or-later
// The Wi-Fi link: one more way for messages between a bridge and the devices
// around this unit. The bridge hands over a key by Zigbee first, and each
// packet is signed with it. docs/wifi-link.md has the protocol; numbers and
// limits must match it.
//
// This side only carries. What the bridge gives it goes out once, to a
// neighbor or a child and to nobody else; what devices send to this unit goes
// to the bridge until that confirms it, for a minute at the most.
#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>

static const uint8_t RELAY_VERSION = 1;
static const uint16_t RELAY_PORT = 0xFCA0;

void relay_begin();
void relay_loop();

bool relay_ready();  // a bridge has handed over its key, and it isn't switched off
void relay_joined(const uint8_t *network);  // its extended PAN ID; forgets the key of another one

// The key from the coordinator, 16 bytes, or none to forget it. A ZCL status.
uint8_t relay_key(const uint8_t *key, uint8_t len);
// Something a device sent to this unit, for the bridge, and millis() when it
// came. False when it isn't kept, so that nobody confirms it to the device.
bool relay_heard(uint32_t at, uint16_t node, uint16_t profile, uint16_t cluster, uint8_t endpoint, uint8_t lqi, const uint8_t *m, uint8_t n);
bool relay_sent(uint16_t tag, bool delivered);  // false when the message wasn't the relay's

bool relay_lost();    // once each time the bridge falls silent
bool relay_in_use();  // a message to a device is on its way. Not one from a device: some report without a pause
void relay_let_go();  // an update needs the memory: gives up what hasn't gone out yet

void relay_status(JsonObject o);

// zr_udp.cpp. Reads one packet, 0 when there is none; listens while it is on.
void udp_listen(bool on);
uint16_t udp_read(uint8_t *d, uint16_t size, uint32_t &ip, uint16_t &port);
bool udp_write(uint32_t ip, uint16_t port, const uint8_t *d, uint16_t n);  // false when it didn't go out
