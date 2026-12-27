// SPDX-License-Identifier: GPL-3.0-or-later
// Takes a firmware file as it arrives: an ESP8266 image (0xE9) or a gzipped one
// (0x1F). With "official versions only" on, it has to carry the project's
// signature; with it off any firmware will do, Tasmota included. The current
// image keeps running until the core's eboot copies the new one into place at
// the restart.
#pragma once
#include <stddef.h>
#include <stdint.h>

void upload_start();
void upload_data(const uint8_t *p, size_t n);
void upload_end();
void upload_aborted();
const char *upload_error();  // "" once a whole image is in place for the restart
size_t upload_size();
