// SPDX-License-Identifier: GPL-3.0-or-later
#include "zr_upload.h"

#include <Arduino.h>
#include <Updater.h>
#include <eboot_command.h>

#include <memory>
#include <new>

#include "zr_image.h"
#include "zr_log.h"
#include "zr_ota.h"
#include "zr_settings.h"
#include "zr_signature.h"

static const char *error = "";
static bool started = false;
static bool staged = false;  // eboot has been told to install it
static ImageCheck image;
static std::unique_ptr<SignatureCheck> signature;  // only when one is asked for

// What is in place must not outlive the upload that brought it: the next file
// is written over it, and eboot would install whatever part of that arrived.
static void forget() {
  if (staged) eboot_command_clear();
  if (started) Update.end(false);
  staged = started = false;
  signature.reset();
}

void upload_start() {
  forget();
  error = "";
  image = ImageCheck();
}

static const char *begin(const uint8_t *p, size_t n) {
  if (ota_busy()) return "busy";
  if (p[0] != 0xE9 && p[0] != 0x1F) return "not_firmware";
  if (p[0] == 0xE9 && n > 3 && ESP.magicFlashChipSize(p[3] >> 4) > ESP.getFlashChipRealSize()) return "wrong_flash_size";
  if (settings_signed_only()) {
    signature.reset(new (std::nothrow) SignatureCheck);
    if (!signature) return "no_memory";
  }
  if (!Update.begin((ESP.getFreeSketchSpace() - 0x1000) & 0xFFFFF000, U_FLASH)) return "no_space";
  started = true;
  return "";
}

void upload_data(const uint8_t *p, size_t n) {
  if (*error || !n) return;
  if (!started) error = begin(p, n);
  if (*error) return;
  image.feed(p, n);
  if (signature) signature->feed(p, n);
  if (Update.write(const_cast<uint8_t *>(p), n) == n) return;
  forget();
  error = "write_failed";
}

void upload_end() {
  if (*error || !started) return;
  if (!image.whole(ESP.getFlashChipRealSize())) {
    forget();
    error = "verify_failed";
    return;
  }
  if (signature) {
    const char *why = signature->verdict();
    if (*why) {
      forget();
      error = why;
      return;
    }
    signature.reset();
  }
  started = false;
  staged = Update.end(true);
  if (staged) {
    zlog("ota", "image of %u bytes staged", (unsigned)image.size);
  } else {
    zlog("ota", "verify failed, error %u", Update.getError());
    error = "verify_failed";
  }
}

void upload_aborted() {
  forget();
  error = "aborted";
}

const char *upload_error() { return staged ? "" : *error ? error : "empty"; }
size_t upload_size() { return image.size; }
