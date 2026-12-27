// SPDX-License-Identifier: GPL-3.0-or-later
// Online updates. A small manifest at a fixed address on the project's GitHub
// names the newest release, and a second one the newest beta, or that release
// once it is newer; tools/release.py writes both. The router reads the one of
// its channel once a day and installs only when asked to on the page. The
// addresses and the manifests' fields are frozen: installed routers read them.
// A build that isn't
// the project's own is offered the newest release whatever its number: the way
// back to an official version.
#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>

void ota_loop();
bool ota_check();                           // false while something else runs
const char *ota_install(const char *version);  // "" when it started, else why not
bool ota_has_beta();                        // whether this build knows of betas
bool ota_forget();                          // what the last check found; false while something else runs
bool ota_busy();                            // memory is short: answer briefly
bool ota_installing();
void ota_progress(char *text, size_t size);  // the short answer to /api/status, as JSON
void ota_status(JsonObject o);
void ota_told();                             // a page has been sent the state
