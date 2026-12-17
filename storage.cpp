#include "storage.h"
#include <SD.h>
#include <SPI.h>
#include <FS.h>
#include <algorithm>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static SPIClass sdSPI(HSPI);
static bool g_sdReady = false;
static SemaphoreHandle_t sdMutex = nullptr;

bool storage_is_ready() { return g_sdReady; }

bool storage_lock() {
  if (!sdMutex) return false;
  xSemaphoreTakeRecursive(sdMutex, portMAX_DELAY);
  return true;
}

void storage_unlock() {
  if (sdMutex) xSemaphoreGiveRecursive(sdMutex);
}

bool storage_init() {
  sdMutex = xSemaphoreCreateRecursiveMutex();
  sdSPI.begin(SD_SCK_PIN, SD_MISO_PIN, SD_MOSI_PIN, SD_CS_PIN);
  if (!SD.begin(SD_CS_PIN, sdSPI, 20000000)) {
    Serial.println("[SD] Mount failed.");
    g_sdReady = false;
    return false;
  }
  uint8_t cardType = SD.cardType();
  if (cardType == CARD_NONE) {
    Serial.println("[SD] No card attached.");
    g_sdReady = false;
    return false;
  }
  Serial.printf("[SD] Ready. Size: %llu MB\n", SD.cardSize() / (1024 * 1024));
  g_sdReady = true;
  return true;
}

static bool hasExt(const char *name, const char *ext) {
  String n = String(name);
  n.toLowerCase();
  String e = String(ext);
  e.toLowerCase();
  return n.endsWith(e);
}

bool storage_is_audio_file(const char* name) {
  if (!name) return false;
  return hasExt(name, ".mp3") || hasExt(name, ".wav") || hasExt(name, ".flac") ||
         hasExt(name, ".aac") || hasExt(name, ".m4a") || hasExt(name, ".ogg");
}

const char* storage_basename(const char* path) {
  if (!path) return "";
  const char *p = strrchr(path, '/');
  return p ? (p + 1) : path;
}

String storage_parent_path(const char *path) {
  if (!path || !*path) return "/";
  String p = path;
  int idx = p.lastIndexOf('/');
  if (idx <= 0) return "/";
  return p.substring(0, idx);
}

static String normalizeDir(const char *dir) {
  if (!dir || !*dir) return "/";
  String d = dir;
  if (!d.startsWith("/")) d = "/" + d;
  while (d.length() > 1 && d.endsWith("/")) d.remove(d.length() - 1);
  return d;
}

// File.name() on ESP32 may already be a full path. Normalize it so that the
// returned path is always absolute and has no duplicated separators.
static String resolveFull(const char *dir, const String &name) {
  if (name.startsWith("/")) return name;
  String n = name;
  if (n.indexOf('/') >= 0) n = storage_basename(n.c_str());
  String d = normalizeDir(dir);
  if (d == "/") return "/" + n;
  return d + "/" + n;
}

String storage_join_path(const char *parent, const char *name) {
  if (!name) return normalizeDir(parent);
  return resolveFull(parent, String(name));
}

static bool nameLess(const String &a, const String &b) {
  String la = a; la.toLowerCase();
  String lb = b; lb.toLowerCase();
  return la < lb;
}

static bool trackLess(const TrackInfo &a, const TrackInfo &b) {
  String fa = a.folder; fa.toLowerCase();
  String fb = b.folder; fb.toLowerCase();
  if (fa != fb) return fa < fb;
  return nameLess(String(a.name), String(b.name));
}

static void addTrack(const String &full, const char *folder,
                     std::vector<TrackInfo> &out) {
  if ((int)out.size() >= MAX_PLAYLIST) return;
  for (const auto &e : out) {
    if (strcmp(e.path, full.c_str()) == 0) return; // de-duplicate
  }
  TrackInfo t = {};
  strncpy(t.path, full.c_str(), MAX_PATH_LEN - 1);
  const char *bn = storage_basename(full.c_str());
  strncpy(t.name, bn, MAX_NAME_LEN - 1);
  String f = folder ? folder : storage_parent_path(full.c_str()).c_str();
  strncpy(t.folder, f.c_str(), MAX_PATH_LEN - 1);
  out.push_back(t);
  Serial.printf("[SD] Found: %s\n", t.path);
}

// Assumes sdMutex is held by the caller.
static void scanFlatLocked(const char *dir, std::vector<TrackInfo> &out) {
  String d = normalizeDir(dir);
  File root = SD.open(d.c_str());
  if (!root || !root.isDirectory()) {
    if (!root) Serial.printf("[SD] Failed to open dir: %s\n", d.c_str());
    return;
  }
  File file = root.openNextFile();
  while (file) {
    if ((int)out.size() >= MAX_PLAYLIST) break;
    if (!file.isDirectory()) {
      String full = resolveFull(d.c_str(), String(file.name()));
      if (storage_is_audio_file(full.c_str())) addTrack(full, d.c_str(), out);
    }
    file.close();
    file = root.openNextFile();
  }
  root.close();
}

void storage_list_audio_files_flat(const char *dir, std::vector<TrackInfo> &out) {
  out.clear();
  if (!g_sdReady) return;
  storage_lock();
  scanFlatLocked(dir, out);
  storage_unlock();
  std::sort(out.begin(), out.end(), [](const TrackInfo &a, const TrackInfo &b) {
    return nameLess(String(a.name), String(b.name));
  });
  Serial.printf("[SD] Folder tracks: %d\n", (int)out.size());
}

// Assumes sdMutex is held. Collect subdirectory paths first, then recurse
// after closing the current directory handle (safer with FATFS).
static void scanRecursiveLocked(const char *dir, std::vector<TrackInfo> &out,
                                int depth) {
  if (depth > 8 || (int)out.size() >= MAX_PLAYLIST) return;
  String d = normalizeDir(dir);
  File root = SD.open(d.c_str());
  if (!root || !root.isDirectory()) return;

  std::vector<String> subDirs;
  File file = root.openNextFile();
  while (file) {
    if ((int)out.size() >= MAX_PLAYLIST) break;
    String full = resolveFull(d.c_str(), String(file.name()));
    if (file.isDirectory()) {
      if (full != d) subDirs.push_back(full);
    } else if (storage_is_audio_file(full.c_str())) {
      addTrack(full, d.c_str(), out);
    }
    file.close();
    file = root.openNextFile();
  }
  root.close();

  for (const auto &sub : subDirs) {
    if ((int)out.size() >= MAX_PLAYLIST) break;
    scanRecursiveLocked(sub.c_str(), out, depth + 1);
  }
}

void storage_list_audio_files(const char *dir, std::vector<TrackInfo> &out) {
  out.clear();
  if (!g_sdReady) return;
  storage_lock();
  scanRecursiveLocked(dir, out, 0);
  storage_unlock();
  std::sort(out.begin(), out.end(), trackLess);
  Serial.printf("[SD] Total audio files: %d\n", (int)out.size());
}

bool storage_list_dir(const char *dir, std::vector<DirEntry> &out) {
  out.clear();
  if (!g_sdReady) return false;

  String d = normalizeDir(dir);
  storage_lock();
  File root = SD.open(d.c_str());
  if (!root || !root.isDirectory()) {
    if (root) root.close();
    storage_unlock();
    Serial.printf("[SD] Failed to open dir: %s\n", d.c_str());
    return false;
  }

  File file = root.openNextFile();
  while (file) {
    String full = resolveFull(d.c_str(), String(file.name()));
    const char *bn = storage_basename(full.c_str());
    if (bn[0] != '.') { // skip hidden/system files
      DirEntry e = {};
      strncpy(e.name, bn, MAX_NAME_LEN - 1);
      strncpy(e.path, full.c_str(), MAX_PATH_LEN - 1);
      e.isDir = file.isDirectory();
      out.push_back(e);
    }
    file.close();
    file = root.openNextFile();
  }
  root.close();
  storage_unlock();

  // Folders first, then audio files; hide unsupported files.
  out.erase(std::remove_if(out.begin(), out.end(), [](const DirEntry &e) {
    return !e.isDir && !storage_is_audio_file(e.name);
  }), out.end());
  std::sort(out.begin(), out.end(), [](const DirEntry &a, const DirEntry &b) {
    if (a.isDir != b.isDir) return a.isDir;
    return nameLess(String(a.name), String(b.name));
  });
  return true;
}
