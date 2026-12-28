// SPDX-License-Identifier: GPL-3.0-or-later
// Names of the devices on the network. Zigbee doesn't carry them: they live in
// the coordinator's software. A Tasmota coordinator tells them over HTTP, and
// only when someone asks for them on the page: nothing here runs by itself.
// They are kept in a file, never as a whole in memory.
#pragma once
#include <Arduino.h>
#include <ArduinoJson.h>

void names_begin();
const char *names_file();  // where the names are kept
void names_loop();
// All of them. The old ones and the old address stay until that worked. No
// host: the stored one. "" when it started, else why not.
const char *names_read(const char *host, const char *password);
const char *names_read_one(uint16_t node);
bool names_forget();   // the names, the address and the password
void names_stop();     // drops a reading under way
bool names_busy();
void names_status(JsonObject o);
uint32_t names_rev();  // changes with the names
// Hands out the stored names in pieces: [address, "name", "model"], separated by commas.
size_t names_size();   // of what names_send() sends
void names_send(void (*piece)(const char *text, size_t size));

struct NamedDevice {
  uint16_t node;
  char name[33];
  char model[33];  // "" unless it was asked for alone
};

// Takes Tasmota's answer {"ZbStatus1":[{...},{...}]} apart as it arrives, so
// that no more than one device is in memory.
class NameReader {
 public:
  void reset();
  bool feed(char c);                 // true when a device is complete:
  bool device(NamedDevice &d) const; // this one. False when it has no address
  bool json() const { return begun; }
  bool complete() const { return ended; }     // the list was closed, not cut off
  bool zigbee() const { return !strncmp(key, "ZbStatus", 8); }
  bool unknown_command() const { return !strcmp(key, "Command"); }

 private:
  char text[320], key[12];
  uint16_t len;
  uint8_t depth, key_len;
  bool begun, quoted, escaped, keyed, ended, other;
};
