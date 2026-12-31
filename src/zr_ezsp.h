// SPDX-License-Identifier: GPL-3.0-or-later
// The link to the EFR32's NCP firmware: EZSP commands over ASH, Silicon
// Labs' framing for a UART (UG101). One command is in flight at a time and
// ezsp_cmd() waits for its reply; what the NCP sends on its own accord
// (callbacks) is queued for ezsp_next_callback().
//
// Connecting resets the NCP: ASH has no other way to synchronise. Right
// after a hardware reset the NCP announces itself, and that is enough.
#pragma once
#include <Arduino.h>

#include <functional>

enum class EzspLink : uint8_t { Off, Resetting, Up, Failed };

// One EZSP frame: parameters only, read front to back. Reading past the
// end gives zeros and sets bad.
struct EzspFrame {
  uint32_t at = 0;  // millis() when it came, for a callback: that may have waited
  uint16_t id = 0;
  uint8_t len = 0;
  uint8_t pos = 0;
  bool bad = false;
  uint8_t d[224];

  uint8_t u8() {
    if (pos >= len) {
      bad = true;
      return 0;
    }
    return d[pos++];
  }
  int8_t i8() { return (int8_t)u8(); }
  uint16_t u16() {
    uint16_t v = u8();
    return v | (uint16_t)u8() << 8;
  }
  uint32_t u32() {
    uint32_t v = u16();
    return v | (uint32_t)u16() << 16;
  }
  void bytes(uint8_t *out, size_t n) {
    while (n--) *out++ = u8();
  }
  uint8_t left() const { return len - pos; }
};

// Builds a command's parameters. Overruns set bad, and such a command is not sent.
struct EzspArgs {
  uint8_t len = 0;
  bool bad = false;
  uint8_t d[200];

  EzspArgs &u8(uint8_t v) {
    if (len < sizeof(d)) d[len++] = v;
    else bad = true;
    return *this;
  }
  EzspArgs &u16(uint16_t v) { return u8(v & 0xFF).u8(v >> 8); }
  EzspArgs &u32(uint32_t v) { return u16(v & 0xFFFF).u16(v >> 16); }
  EzspArgs &bytes(const uint8_t *p, size_t n) {
    while (n--) u8(*p++);
    return *this;
  }
  EzspArgs &fill(uint8_t v, size_t n) {
    while (n--) u8(v);
    return *this;
  }
};

// Starts the connection; ezsp_poll() finishes it. booting: the NCP was just
// reset by its pin, so wait for its announcement before asking for a reset.
void ezsp_connect(bool booting);
void ezsp_stop();     // lets go of the UART
void ezsp_poll();     // reads the UART and runs the handshake
// Runs something that blocks for seconds, such as connecting to a server, and
// polls from inside its waits: the NCP resets when its host is silent that long.
void ezsp_serve_during(const std::function<void()> &work);
void ezsp_serve(bool on);  // the same, until it is turned off
EzspLink ezsp_link();
bool ezsp_heard();    // an NCP answered since ezsp_connect()

// Sends a command and waits for its reply. False when the NCP doesn't
// answer or doesn't know the command; a dead link becomes Failed.
bool ezsp_cmd(uint16_t id, const EzspArgs &args, EzspFrame &reply);
bool ezsp_next_callback(EzspFrame &cb);

uint8_t ezsp_version();        // 0 until known
const char *ezsp_stack_version();  // "9.1.2.0"
uint32_t ezsp_dropped();       // callbacks lost because the queue was full
