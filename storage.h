#pragma once
#include <Arduino.h>
#include <vector>
#include "config.h"

struct TrackInfo {
  char path[MAX_PATH_LEN];
  char name[MAX_NAME_LEN];
  char folder[MAX_PATH_LEN];   // parent folder of the track
};

// One entry returned by storage_list_dir()
struct DirEntry {
  char name[MAX_NAME_LEN];
  char path[MAX_PATH_LEN];
  bool isDir;
};

bool storage_init();
bool storage_is_ready();

// Thread-safe access to the SD card. Public storage helpers lock internally,
// but audio code must also take this lock around raw file reads/closes.
bool storage_lock();
void storage_unlock();

// List the immediate children of `dir` (folders first, then audio files,
// sorted by name). Returns false if the directory cannot be opened.
bool storage_list_dir(const char *dir, std::vector<DirEntry> &out);

// Non-recursive list of audio files directly inside `dir` (used as the
// play queue when a file is opened from the folder browser).
void storage_list_audio_files_flat(const char *dir, std::vector<TrackInfo> &out);

// Recursive scan of all audio files under `dir` (used for "All Songs").
void storage_list_audio_files(const char *dir, std::vector<TrackInfo> &out);

// Path helpers
String storage_join_path(const char *parent, const char *name);
String storage_parent_path(const char *path);
const char* storage_basename(const char* path);
bool storage_is_audio_file(const char* name);
