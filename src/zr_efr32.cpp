// SPDX-License-Identifier: GPL-3.0-or-later
#include "zr_efr32.h"

#include <ESP8266WiFi.h>

#include "zr_log.h"

static const uint8_t PIN_RESET = 4;
static const uint8_t PIN_BOOT = 5;

static Efr32Mode mode = Efr32Mode::Running;
static WiFiServer *server = nullptr;
static WiFiClient client;
static uint16_t port = 0;
static uint32_t rx_bytes = 0, tx_bytes = 0;
static uint32_t moved_at = 0;  // when the bridge last carried something
static bool moved = false;
static uint32_t boot_release_at = 0;
static uint32_t resets = 0;

void efr32_begin() {
  digitalWrite(PIN_RESET, HIGH);
  digitalWrite(PIN_BOOT, HIGH);
  pinMode(PIN_RESET, OUTPUT);
  pinMode(PIN_BOOT, OUTPUT);
  Serial.setRxBufferSize(2048);  // about 180 ms of data, for loops that write flash
  Serial.begin(115200, SERIAL_8N1);
  Serial.setDebugOutput(false);
}

static void pulse_reset() {
  digitalWrite(PIN_RESET, LOW);
  delay(20);
  digitalWrite(PIN_RESET, HIGH);
  resets++;
}

void efr32_reset() {
  digitalWrite(PIN_BOOT, HIGH);
  pulse_reset();
  mode = Efr32Mode::Running;
  zlog("efr32", "reset, application");
}

void efr32_enter_bootloader() {
  digitalWrite(PIN_BOOT, LOW);
  pulse_reset();
  boot_release_at = millis() + 200;  // the bootloader samples the pin right after reset
  mode = Efr32Mode::Bootloader;
  zlog("efr32", "reset, bootloader");
}

void efr32_press(uint32_t ms) {
  digitalWrite(PIN_BOOT, LOW);
  boot_release_at = millis() + ms;
  zlog("efr32", "pairing button held for %u ms", (unsigned)ms);
}

void efr32_hold(bool held) {
  if (held) {
    digitalWrite(PIN_BOOT, HIGH);
    digitalWrite(PIN_RESET, LOW);
    mode = Efr32Mode::Held;
    zlog("efr32", "held in reset");
  } else {
    efr32_reset();
  }
}

Efr32Mode efr32_mode() { return mode; }

const char *efr32_mode_name() {
  switch (mode) {
    case Efr32Mode::Bootloader: return "bootloader";
    case Efr32Mode::Held: return "held";
    default: return "running";
  }
}

bool bridge_start(uint16_t p) {
  if (!p) return false;
  bridge_stop();
  server = new WiFiServer(p);
  server->begin();
  server->setNoDelay(true);
  port = p;
  zlog("efr32", "serial bridge on TCP %u", p);
  return true;
}

void bridge_stop() {
  if (client) client.stop();
  if (server) {
    server->stop();
    delete server;
    server = nullptr;
    zlog("efr32", "serial bridge off");
  }
  port = 0;
}

bool bridge_busy() { return server && moved; }
bool bridge_active() { return server != nullptr; }
uint16_t bridge_port() { return port; }
String bridge_client() { return (client && client.connected()) ? client.remoteIP().toString() : String(); }
uint32_t efr32_rx_bytes() { return rx_bytes; }
uint32_t efr32_tx_bytes() { return tx_bytes; }

void efr32_loop() {
  if (moved && millis() - moved_at > 200) moved = false;
  if (boot_release_at && (int32_t)(millis() - boot_release_at) >= 0) {
    digitalWrite(PIN_BOOT, HIGH);
    boot_release_at = 0;
  }

  uint8_t buf[256];
  if (server) {
    if (server->hasClient()) {
      WiFiClient incoming = server->accept();
      if (client && client.connected()) client.stop();
      client = incoming;
      client.setNoDelay(true);
      zlog("efr32", "serial bridge client %s", client.remoteIP().toString().c_str());
    }
    if (client && client.connected()) {
      int n;
      while ((n = client.available()) > 0) {
        if (n > (int)sizeof(buf)) n = sizeof(buf);
        n = client.read(buf, n);
        if (n <= 0) break;
        Serial.write(buf, n);
        tx_bytes += n;
        moved_at = millis();
        moved = true;
      }
      while ((n = Serial.available()) > 0) {
        if (n > (int)sizeof(buf)) n = sizeof(buf);
        n = Serial.readBytes(buf, n);
        client.write(buf, n);
        rx_bytes += n;
        moved_at = millis();
        moved = true;
      }
      return;
    }
  }
  // A bridge without a client: count and drop what the EFR32 sends. With
  // no bridge the EZSP host reads the UART.
  if (!server && mode == Efr32Mode::Running) return;
  while (efr32_read() >= 0) {
  }
}

bool efr32_uart_free() { return !server && mode == Efr32Mode::Running; }
uint32_t efr32_resets() { return resets; }

int efr32_read() {
  int b = Serial.read();
  if (b >= 0) rx_bytes++;
  return b;
}

void efr32_write(uint8_t b) {
  Serial.write(b);
  tx_bytes++;
}
