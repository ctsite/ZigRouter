// SPDX-License-Identifier: GPL-3.0-or-later
// Which of two versions is the newer one: 0.7.0, or a beta of it, 0.7.0-beta.1.
// beta.0 is never released: a candidate to try before the first one.
#pragma once
#include <stdio.h>
#include <string.h>

struct Version {
  unsigned part[3] = {0, 0, 0}, beta = 0;  // beta: its number and 1, or 0 for the release itself
};

// Only what is written like that, to its last character.
inline bool version_read(const char *text, Version *v) {
  int end = 0;
  *v = Version();
  if (sscanf(text, "%3u.%3u.%3u%n", &v->part[0], &v->part[1], &v->part[2], &end) != 3) return false;
  text += end;
  if (!*text) return true;
  end = 0;
  if (sscanf(text, "-beta.%3u%n", &v->beta, &end) != 1 || !end || text[end]) return false;
  v->beta++;
  return true;
}

// A release comes after all of its betas, and beta.10 after beta.9.
inline bool version_newer(const char *a, const char *b) {
  Version x, y;
  if (!version_read(a, &x)) return false;
  version_read(b, &y);
  for (int i = 0; i < 3; i++)
    if (x.part[i] != y.part[i]) return x.part[i] > y.part[i];
  return x.beta != y.beta && (!x.beta || (y.beta && x.beta > y.beta));
}
