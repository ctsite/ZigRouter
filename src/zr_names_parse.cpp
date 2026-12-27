// SPDX-License-Identifier: GPL-3.0-or-later
// Apart from zr_names.cpp so that test/host can build it.
#include "zr_names.h"

// Copies what fits and never ends inside a character: Tasmota cuts names at
// 32 bytes wherever that falls.
static void copy_text(char *to, size_t size, const char *from) {
  size_t n = 0;
  for (; *from && n < size - 1; from++)
    if ((uint8_t)*from >= 0x20 && *from != 0x7F) to[n++] = *from;
  size_t at = n;
  while (at && ((uint8_t)to[at - 1] & 0xC0) == 0x80) at--;
  if (at) {
    uint8_t lead = to[at - 1];
    size_t want = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
    if (n - (at - 1) < want) n = at - 1;
  }
  to[n] = '\0';
}

void NameReader::reset() {
  len = depth = key_len = 0;
  key[0] = '\0';
  begun = quoted = escaped = keyed = ended = other = false;
}

bool NameReader::feed(char c) {
  if (ended || other) return false;
  if (!begun) {
    if (c == '{') begun = true, depth = 1;
    else if (!isspace((uint8_t)c)) other = true;
    return false;
  }
  if (depth >= 3 && len < sizeof(text)) text[len++] = c;  // a long one loses its end, which nobody needs
  if (quoted) {
    if (escaped) escaped = false;
    else if (c == '\\') escaped = true;
    else if (c == '"') {
      quoted = false;
      keyed = true;
    } else if (!keyed && key_len < sizeof(key) - 1) {
      key[key_len++] = c;
      key[key_len] = '\0';
    }
    return false;
  }
  if (c == '"') quoted = true;
  else if (c == '{' || c == '[') {
    if (++depth == 3) {
      len = 0;
      text[len++] = c;
    }
  } else if (c == ']') {
    if (--depth == 1) ended = true;
  } else if (c == '}') {
    if (depth == 2) {  // where a "]" belongs: the list was cut, and its web server closed the rest
      other = true;
      return false;
    }
    if (--depth == 2) return true;
    if (!depth) ended = true;
  }
  return false;
}

bool NameReader::device(NamedDevice &out) const {
  JsonDocument filter, d;
  filter["Device"] = filter["Name"] = filter["ModelId"] = true;
  DeserializationError err = deserializeJson(d, text, len, DeserializationOption::Filter(filter));
  if (err && err != DeserializationError::IncompleteInput) return false;
  const char *node = d["Device"] | "";
  if (strncmp(node, "0x", 2)) return false;
  out.node = strtoul(node + 2, nullptr, 16);
  copy_text(out.name, sizeof(out.name), d["Name"] | "");
  copy_text(out.model, sizeof(out.model), d["ModelId"] | "");
  return true;
}
