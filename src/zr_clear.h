// SPDX-License-Identifier: GPL-3.0-or-later
// Empties a folder of a file system but for the files to keep at its top.
#pragma once
#include <Arduino.h>

// Returns how many files went. One is removed at a time, each from a fresh
// list, so that nothing goes while the list is read. A folder goes with its
// last file, and opening one that is gone lists its parent's files that begin
// with the same letters: hence the question before each list.
template <typename Fs, typename Keep>
uint16_t clear_folder(Fs &fs, const String &dir, Keep keep, uint8_t depth = 0) {
  uint16_t gone = 0;
  while (!depth || fs.exists(dir)) {
    String path;
    bool folder = false;
    {
      auto d = fs.openDir(dir);
      while (!path.length() && d.next()) {
        String name = d.fileName();
        if (!depth && keep(name)) continue;
        path = dir + "/" + name;
        folder = d.isDirectory();
      }
    }
    if (!path.length()) break;
    if (!folder) {
      if (!fs.remove(path)) break;  // or this would never end
      gone++;
    } else {
      if (depth < 4) gone += clear_folder(fs, path, keep, depth + 1);
      fs.rmdir(path);
      if (fs.exists(path)) break;
    }
    yield();
  }
  return gone;
}
