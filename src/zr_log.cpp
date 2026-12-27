// SPDX-License-Identifier: GPL-3.0-or-later
#include "zr_log.h"

#include <stdarg.h>

static const size_t RING = 3072;
static char ring[RING];
static size_t head = 0;   // next write position
static bool wrapped = false;

static void put(const char *s, size_t n) {
  for (size_t i = 0; i < n; i++) {
    ring[head++] = s[i];
    if (head == RING) {
      head = 0;
      wrapped = true;
    }
  }
}

void zlog_P(PGM_P tag, PGM_P fmt, ...) {
  char line[192];
  uint32_t ms = millis();
  int n = snprintf_P(line, sizeof(line), PSTR("%5lu.%03lu %-5s "), (unsigned long)(ms / 1000), (unsigned long)(ms % 1000),
                     tag);
  if (n < 0) return;
  va_list ap;
  va_start(ap, fmt);
  int m = vsnprintf_P(line + n, sizeof(line) - n - 1, fmt, ap);
  va_end(ap);
  if (m < 0) return;
  size_t len = strnlen(line, sizeof(line) - 2);
  line[len++] = '\n';
  put(line, len);
}

ZlogText zlog_text() {
  if (!wrapped) return {ring, ring, head, 0};
  // The oldest byte is at head; drop the partial line that starts there.
  size_t start = head;
  size_t n = RING;
  while (n && ring[start] != '\n') {
    start = (start + 1) % RING;
    n--;
  }
  if (n) {
    start = (start + 1) % RING;
    n--;
  }
  // n bytes run from start up to head, wrapping once at most.
  size_t first = RING - start;
  if (first > n) first = n;
  return {ring + start, ring, first, n - first};
}
