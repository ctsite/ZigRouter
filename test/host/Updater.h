// SPDX-License-Identifier: GPL-3.0-or-later
// The updater's behavior that src/zr_upload.cpp relies on: any .gz passes.
#pragma once
#include <cstddef>
#include <cstdint>
#define U_FLASH 0
struct UpdaterClass {
  bool begin(size_t size, int command);
  size_t write(uint8_t *p, size_t n);
  bool end(bool even_if_remaining);
  uint8_t getError() { return 0; }
};
extern UpdaterClass Update;
