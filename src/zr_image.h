// SPDX-License-Identifier: GPL-3.0-or-later
// Tells a firmware file that was cut short from a whole one while it goes by.
// The core's updater takes any file that begins right, and at the restart the
// boot loader would write it over the firmware that runs now: only opening the
// case helps then.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

struct ImageCheck {
  size_t size = 0;

  void feed(const uint8_t *p, size_t n) {
    if (!size && n) packed = p[0] == 0x1F;
    for (size_t i = n > 4 ? n - 4 : 0; i < n; i++) tail = tail >> 8 | (uint32_t)p[i] << 24;
    // A plain image is a head of 8 bytes, then parts with 8 bytes before each.
    while (!packed && !bad && !done && next < size + n) {
      size_t from = next + got - size, room = sizeof(head) - got, take = n - from < room ? n - from : room;
      memcpy(head + got, p + from, take);
      got += take;
      if (got < 8) break;
      got = 0;
      next += 8;
      read_head();
    }
    size += n;
  }
  // A checksum follows the last part of a plain image. The last four bytes of a
  // .gz say how big it is unpacked.
  bool whole(uint32_t flash) const { return packed ? tail > size && tail <= flash : done && !bad && size > next; }

 private:
  void read_head() {
    if (parts) {
      uint32_t length = head[4] | head[5] << 8 | head[6] << 16 | (uint32_t)head[7] << 24;
      bad = length > 0x400000;
      next += length;
      parts--;
    } else {
      bad = head[0] != 0xE9 || !head[1];
      parts = head[1];
    }
    if (parts || bad) return;
    // The core puts its boot loader first and the firmware proper at 0x1000.
    if (next < 0x1000) next = 0x1000;
    else done = true;
  }

  size_t next = 0;    // where the next head is, in the end where the last part ends
  uint32_t tail = 0;
  uint8_t head[8], got = 0, parts = 0;
  bool packed = false, bad = false, done = false;
};
