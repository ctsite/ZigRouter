// SPDX-License-Identifier: GPL-3.0-or-later
// Whose page a request comes from. The unit has no login, and any page the
// user opens may send requests to every address at home. Browsers name the
// page's own site then, in Origin, for whatever isn't a plain GET.
#pragma once
#include <string.h>
#include <strings.h>

// curl, the tools and an upload that rescues a unit name nobody, and pass. A
// page of the unit's own names the host it was asked under, whatever that is:
// its address, its name, or what a router calls it. "null" is a page that
// hides where it is from.
inline bool own_origin(const char *origin, const char *host) {
  return !*origin || (*host && !strncasecmp(origin, "http://", 7) && !strcasecmp(origin + 7, host));
}
