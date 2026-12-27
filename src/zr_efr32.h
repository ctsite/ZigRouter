// SPDX-License-Identifier: GPL-3.0-or-later
// The EFR32: its two control pins and its UART (the ESP8266's UART0 on
// GPIO1/GPIO3, 115200 8N1). GPIO4 is its reset and GPIO5 its boot select,
// both active low; they are driven high before they become outputs, so an
// ESP8266 restart never resets the router.
//
// The UART can be lent to a TCP client (the "serial bridge"), the same
// thing Tasmota's TCPStart gives: the Mac reaches the EFR32 application
// or its Gecko bootloader through it. Otherwise it belongs to the EZSP host
// (zr_ezsp), which must stay off it while efr32_uart_free() is false.
#pragma once
#include <Arduino.h>

enum class Efr32Mode : uint8_t { Running, Bootloader, Held };

void efr32_begin();
void efr32_loop();

void efr32_reset();             // pulse reset, start the application
void efr32_enter_bootloader();  // boot select low through a reset pulse
void efr32_hold(bool held);     // keep it in reset (or release)
// Holds the boot select pin (PA00) low without a reset. The original
// router firmware reads PA00 as its pairing button.
void efr32_press(uint32_t ms);
Efr32Mode efr32_mode();
const char *efr32_mode_name();

bool bridge_start(uint16_t port);
void bridge_stop();
bool bridge_active();
uint16_t bridge_port();
String bridge_client();
bool bridge_busy();       // bytes passed in the last moment

bool efr32_uart_free();   // the application runs and no bridge has the UART
uint32_t efr32_resets();  // counts resets, so the host notices one
int efr32_read();         // one byte, or -1
void efr32_write(uint8_t b);
uint32_t efr32_rx_bytes();
uint32_t efr32_tx_bytes();
