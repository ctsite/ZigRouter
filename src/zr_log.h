// SPDX-License-Identifier: GPL-3.0-or-later
// Log lines kept in a RAM ring for the Logs page. UART0 belongs to the
// EFR32, so nothing is ever printed to Serial.
#pragma once
#include <Arduino.h>

// The texts stay in flash: on the ESP8266 a plain string constant takes RAM
// for good, and these came to 4 KB.
#define zlog(tag, fmt, ...)                      \
  do {                                           \
    if (0) zlog_check(fmt, ##__VA_ARGS__);       \
    zlog_P(PSTR(tag), PSTR(fmt), ##__VA_ARGS__); \
  } while (0)
void zlog_P(PGM_P tag, PGM_P fmt, ...);
// Never called: lets the compiler compare the format with the arguments.
__attribute__((format(printf, 1, 2))) inline void zlog_check(const char *, ...) {}

// The ring's text, oldest line first, in up to two pieces.
struct ZlogText {
  const char *first, *rest;
  size_t first_len, rest_len;
};
ZlogText zlog_text();
