// SPDX-License-Identifier: GPL-3.0-or-later
#include <ESP8266WiFi.h>
#include <WiFiUdp.h>

#include "zr_relay.h"

static WiFiUDP udp;
static bool listening = false;

void udp_listen(bool on) {
  if (on == listening) return;
  if (on) listening = udp.begin(RELAY_PORT);
  else udp.stop(), listening = false;
}

uint16_t udp_read(uint8_t *d, uint16_t size, uint32_t &ip, uint16_t &port) {
  if (!listening) return 0;
  int n = udp.parsePacket();
  if (n <= 0) return 0;
  ip = udp.remoteIP().v4();
  port = udp.remotePort();
  // One byte too many tells of a packet that is too long; the next call drops its rest.
  return udp.read(d, min(n, (int)size));
}

bool udp_write(uint32_t ip, uint16_t port, const uint8_t *d, uint16_t n) {
  if (!listening || !udp.beginPacket(IPAddress(ip), port)) return false;
  udp.write(d, n);
  return udp.endPacket();
}
