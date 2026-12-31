// SPDX-License-Identifier: GPL-3.0-or-later
// Just enough of Arduino to build the router logic on a computer.
#pragma once
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <algorithm>
using std::max;
using std::min;
using String = std::string;
using PGM_P = const char *;
#define PSTR(s) (s)
#define snprintf_P snprintf
#define strncpy_P strncpy
class Print;
uint32_t millis();
uint64_t micros64();
void delay(uint32_t ms);
inline void yield() {}
struct EspClass {
  uint32_t getFlashChipRealSize() { return 2097152; }
  uint32_t getFreeSketchSpace() { return 1048576; }
  uint32_t getMaxFreeBlockSize() { return free_block; }
  uint32_t getFreeHeap() { return free_block; }
  uint32_t free_block = 30000;
  uint32_t random() { return seed = seed * 1103515245 + 12345; }
  uint32_t seed = 1;
  uint32_t magicFlashChipSize(uint8_t b) { return b == 4 ? 4194304 : b == 3 ? 2097152 : 1048576; }
};
extern EspClass ESP;
