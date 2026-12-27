// SPDX-License-Identifier: GPL-3.0-or-later
// Online updates. A small manifest at a fixed address on the project's GitHub
// names the newest release; tools/release.py writes it. The router looks once
// a day and installs only when asked to on the page. The address and the
// manifest's fields are frozen: installed routers read them. A build that isn't
// the project's own is offered the newest release whatever its number: the way
// back to an official version.
#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>

void ota_loop();
bool ota_check();                           // false while something else runs
const char *ota_install(const char *version);  // "" when it started, else why not
bool ota_busy();                            // memory is short: answer briefly
bool ota_installing();
void ota_progress(char *text, size_t size);  // the short answer to /api/status, as JSON
void ota_status(JsonObject o);
void ota_told();                             // a page has been sent the state
