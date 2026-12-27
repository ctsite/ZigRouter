// SPDX-License-Identifier: GPL-3.0-or-later
// The web UI and its JSON API on port 80.
#pragma once

void web_begin();
void web_loop();
bool web_restarting();
void web_restart_soon();
