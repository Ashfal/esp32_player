#include "audio_player.h"
#include "storage.h"
#include "level_meter.h"
#include "bt_tx.h"

#include <SD.h>
#include <Audio.h>
#include <algorithm>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"

enum AudioCmdType : uint8_t {
  CMD_NONE = 0,
  CMD_SCAN,
  CMD_PLAY_INDEX,
  CMD_PLAY_FILE,
  CMD_PLAY,
  CMD_PAUSE,
  CMD_TOGGLE,
  CMD_STOP,
  CMD_NEXT,
  CMD_PREV,
  CMD_SET_VOL,
  CMD_SET_EQ,
  CMD_SET_ENABLED,
  CMD_SET_OUTPUT_SR
};

struct AudioCmd {
  AudioCmdType type;
  int a;
  int b;
  int c;
  char path[MAX_PATH_LEN];
};

// ESP32-audioI2S owns its I2S driver and audio task. The object is destroyed
// when switching to Bluetooth so the I2S peripheral can be re-initialized by
// ESP_I2S / ESP32-A2DP.
static Audio *audio = nullptr;

static std::vector<TrackInfo> playlist;
static int currentIndex = -1;
static PlayState pstate = PLAY_STOPPED;
static bool enabled = true;
static volatile bool btTxOutput = false;
static volatile uint16_t activeDmaDesc = 0;

static int volume = AUDIO_DEFAULT_VOLUME;
static int eqBass = 0, eqMid = 0, eqTreb = 0;

static uint32_t elapsedSec = 0;
static uint32_t durationSec = 0;
static volatile bool eofFlag = false;
static volatile bool audioObjectAlive = false;

static QueueHandle_t cmdQueue = nullptr;
static SemaphoreHandle_t stateMutex = nullptr;
static SemaphoreHandle_t audioCtrlMutex = nullptr; // protects decoder/output objects
static TaskHandle_t audioTaskHandle = nullptr;

static char currentNameBuf[MAX_NAME_LEN] = "(no track)";

// ---------- locks ----------
static void lockState() { if (stateMutex) xSemaphoreTakeRecursive(stateMutex, portMAX_DELAY); }
static void unlockState() { if (stateMutex) xSemaphoreGiveRecursive(stateMutex); }
static void lockAudio() { if (audioCtrlMutex) xSemaphoreTake(audioCtrlMutex, portMAX_DELAY); }
static void unlockAudio() { if (audioCtrlMutex) xSemaphoreGive(audioCtrlMutex); }

static void setCurrentNameFromIndex_nolock() {
  if (currentIndex >= 0 && currentIndex < (int)playlist.size()) {
    strncpy(currentNameBuf, playlist[currentIndex].name, sizeof(currentNameBuf) - 1);
    currentNameBuf[sizeof(currentNameBuf) - 1] = 0;
  } else {
    strncpy(currentNameBuf, "(no track)", sizeof(currentNameBuf) - 1);
  }
}

// ---------- ESP32-audioI2S info callback (VU + end-of-file) ----------
static void audioInfoCb(Audio::msg_t msg) {
  if (msg.e == Audio::evt_eof) {
    eofFlag = true;
    return;
  }
  if (msg.e == Audio::evt_vu) {
    float l = 0.0f, r = 0.0f, pl = 0.0f, pr = 0.0f;
    if (msg.vec1.size() > 0) l  = msg.vec1[0] / 255.0f;
    if (msg.vec1.size() > 1) r  = msg.vec1[1] / 255.0f;
    if (msg.vec1.size() > 2) pl = msg.vec1[2] / 255.0f;
    if (msg.vec1.size() > 3) pr = msg.vec1[3] / 255.0f;
    LevelMeter::set(std::max(l, r), std::max(pl, pr));
  }
}

// Override weak hook from ESP32-audioI2S (runs after VU, EQ, mono, and Gain).
void audio_process_i2s(int32_t *outBuff, int16_t validSamples, bool *continueI2S) {
  if (!bt_tx_is_active()) return;
  if (validSamples > 0 && outBuff) {
    if (bt_tx_is_connected()) {
      bt_tx_push_pcm_s32(outBuff, (size_t)validSamples);
    }
    // Mute local wired I2S DAC while keeping I2S DMA running so it paces the
    // decoder at exactly 44.1 kHz and preserves VU meter updates.
    memset(outBuff, 0, (size_t)validSamples * sizeof(int32_t));
  }
  if (continueI2S) *continueI2S = true;
}

// ---------- audio object lifecycle (caller holds audioCtrlMutex) ----------
static void createAudioLocked() {
  if (audio) return;
  audio = new Audio();
  audioObjectAlive = true;
  Audio::audio_info_callback = audioInfoCb;

  // Library decoder task stays on core 1; our SD feeder task runs on core 0.
  // This keeps FLAC decoding from being starved by the feeder.
  audio->setAudioTaskCore(1);

  // Bigger I2S DMA buffer (~170ms @48kHz) helps wired FLAC playback, but costs
  // 64 KB of internal DMA DRAM. In BT TX mode Bluedroid also needs ~120 KB of
  // internal DRAM and bt_tx already has a 64 KB PSRAM ring buffer, so use 8
  // descriptors (16 KB) to save 48 KB of internal DRAM.
  uint16_t desc = btTxOutput ? 8 : 32;
  activeDmaDesc = desc;
  audio->settings.DMA_DESC_NUM = desc;

  audio->setPinout(I2S_BCLK_PIN, I2S_LRC_PIN, I2S_DOUT_PIN);
  audio->settings.VU_LEVEL = true;   // feed our VU meter from evt_vu
  audio->setOutputSampleRate(btTxOutput ? Audio::SR_44100 : Audio::SR_ORIGIN);
  audio->setTone(eqBass, eqMid, eqTreb);
  audio->setVolume(volume);
  Serial.printf("[Audio] ESP32-audioI2S initialized (DMA_DESC_NUM=%u).\n", desc);
}

static void destroyAudioLocked() {
  if (!audio) return;
  audio->stopSong();
  delete audio;   // destructor releases the I2S channel
  audio = nullptr;
  audioObjectAlive = false;
  LevelMeter::set(0.0f, 0.0f);
  Serial.println("[Audio] I2S released.");
}

static void stopSongLocked() {
  if (audio) audio->stopSong();
  eofFlag = false;
  bt_tx_clear_buffer();
  LevelMeter::set(0.0f, 0.0f);
}

// ---------- internal helpers (audio task context) ----------
static bool startFile(int index) {
  char path[MAX_PATH_LEN] = {0};
  lockState();
  if (index < 0 || index >= (int)playlist.size()) { unlockState(); return false; }
  strncpy(path, playlist[index].path, sizeof(path) - 1);
  currentIndex = index;
  setCurrentNameFromIndex_nolock();
  unlockState();

  stopSongLocked();
  if (!audio) createAudioLocked();

  // SD is shared with the UI folder browser.
  storage_lock();
  bool ok = audio->connecttoFS(SD, path);
  storage_unlock();
  if (!ok) {
    Serial.printf("[Audio] Failed to open: %s\n", path);
    lockState(); pstate = PLAY_STOPPED; unlockState();
    return false;
  }

  audio->setTone(eqBass, eqMid, eqTreb);
  audio->setVolume(volume);

  lockState();
  elapsedSec = 0;
  durationSec = audio->getAudioFileDuration();
  pstate = PLAY_PLAYING;
  unlockState();
  eofFlag = false;
  Serial.printf("[Audio] Playing: %s\n", path);
  return true;
}

static void doScan() {
  std::vector<TrackInfo> found;
  storage_list_audio_files("/", found); // SD access only in audio task
  lockState();
  playlist = found;
  currentIndex = playlist.empty() ? -1 : 0;
  setCurrentNameFromIndex_nolock();
  unlockState();
}

static void doPlay() {
  lockState();
  PlayState st = pstate;
  int idx = currentIndex;
  bool en = enabled;
  int count = (int)playlist.size();
  unlockState();
  if (!en) return;

  if (st == PLAY_PAUSED && audio) {
    audio->pauseResume();          // true pause/resume, keeps file position
    lockState(); pstate = PLAY_PLAYING; unlockState();
    return;
  }
  if (st == PLAY_STOPPED) {
    if (idx < 0 && count > 0) idx = 0;
    if (idx >= 0) startFile(idx);
  }
}

static void doPause() {
  lockState();
  PlayState st = pstate;
  unlockState();
  if (st == PLAY_PLAYING && audio) {
    audio->pauseResume();
    bt_tx_clear_buffer();
    lockState(); pstate = PLAY_PAUSED; unlockState();
  }
}

static void doStop() {
  stopSongLocked();
  lockState();
  pstate = PLAY_STOPPED;
  elapsedSec = 0;
  durationSec = 0;
  unlockState();
}

static void doNext() {
  lockState();
  int count = (int)playlist.size();
  int idx = currentIndex;
  uint32_t el = elapsedSec;
  unlockState();
  if (count <= 0) return;
  int next = idx + 1;
  if (next >= count) next = 0;
  (void)el;
  startFile(next);
}

static void doPrev() {
  lockState();
  int count = (int)playlist.size();
  int idx = currentIndex;
  uint32_t el = elapsedSec;
  unlockState();
  if (count <= 0) return;
  if (el > 3) { startFile(idx); return; }
  int prev = idx - 1;
  if (prev < 0) prev = count - 1;
  startFile(prev);
}

static void handleCommand(const AudioCmd &cmd) {
  // Called with audioCtrlMutex held.
  switch (cmd.type) {
    case CMD_SCAN:
      doScan();
      break;
    case CMD_PLAY_INDEX:
      {
        lockState(); bool en = enabled; unlockState();
        if (en) startFile(cmd.a);
      }
      break;
    case CMD_PLAY_FILE:
      {
        lockState(); bool en = enabled; unlockState();
        if (!en || !cmd.path[0]) break;

        // Queue becomes the contents of the selected file's folder.
        String folder = storage_parent_path(cmd.path);
        std::vector<TrackInfo> found;
        storage_list_audio_files_flat(folder.c_str(), found);

        int idx = -1;
        for (int i = 0; i < (int)found.size(); i++) {
          if (strcmp(found[i].path, cmd.path) == 0) { idx = i; break; }
        }
        if (idx < 0) {
          TrackInfo t = {};
          strncpy(t.path, cmd.path, MAX_PATH_LEN - 1);
          strncpy(t.name, storage_basename(cmd.path), MAX_NAME_LEN - 1);
          strncpy(t.folder, folder.c_str(), MAX_PATH_LEN - 1);
          found.push_back(t);
          idx = 0;
        }
        lockState();
        playlist = found;
        unlockState();
        startFile(idx);
      }
      break;
    case CMD_PLAY: doPlay(); break;
    case CMD_PAUSE: doPause(); break;
    case CMD_TOGGLE:
      {
        lockState(); PlayState st = pstate; unlockState();
        if (st == PLAY_PLAYING) doPause();
        else doPlay();
      }
      break;
    case CMD_STOP: doStop(); break;
    case CMD_NEXT: doNext(); break;
    case CMD_PREV: doPrev(); break;
    case CMD_SET_VOL:
      lockState();
      volume = constrain(cmd.a, 0, AUDIO_MAX_VOLUME);
      unlockState();
      if (audio) audio->setVolume(volume);
      break;
    case CMD_SET_EQ:
      lockState();
      eqBass = constrain(cmd.a, -12, 12);
      eqMid  = constrain(cmd.b, -12, 12);
      eqTreb = constrain(cmd.c, -12, 12);
      unlockState();
      if (audio) audio->setTone(eqBass, eqMid, eqTreb);
      break;
    case CMD_SET_ENABLED:
      lockState(); enabled = (cmd.a != 0); unlockState();
      if (!cmd.a) {
        doStop();
        destroyAudioLocked();  // free I2S for Bluetooth
      } else if (!audio) {
        createAudioLocked();
      }
      break;
    case CMD_SET_OUTPUT_SR:
      {
        bool wantTx = (cmd.a != 0);
        uint16_t wantDesc = wantTx ? 8 : 32;
        btTxOutput = wantTx;
        if (audio && activeDmaDesc != wantDesc) {
          // Rebuild Audio so DMA_DESC_NUM shrinks (BT TX) or grows (Speaker).
          doStop();
          destroyAudioLocked();
          createAudioLocked();
        } else if (audio) {
          audio->setOutputSampleRate(wantTx ? Audio::SR_44100 : Audio::SR_ORIGIN);
        }
      }
      break;
    default: break;
  }
}

// ---------- public API ----------
void audio_player_init() {
  stateMutex = xSemaphoreCreateRecursiveMutex();
  audioCtrlMutex = xSemaphoreCreateMutex();
  cmdQueue = xQueueCreate(16, sizeof(AudioCmd));
  btTxOutput = bt_tx_is_enabled();

  lockAudio();
  createAudioLocked();
  unlockAudio();

  lockState();
  pstate = PLAY_STOPPED;
  setCurrentNameFromIndex_nolock();
  unlockState();
}

void audio_player_loop() {
  lockAudio();

  if (cmdQueue) {
    AudioCmd cmd;
    while (xQueueReceive(cmdQueue, &cmd, 0) == pdTRUE) handleCommand(cmd);
  }

  bool playing = false;
  lockState(); playing = (pstate == PLAY_PLAYING); unlockState();
  if (!playing || !audio) { unlockAudio(); return; }

  // File reads share the SD bus with the UI folder browser.
  storage_lock();
  audio->loop();
  storage_unlock();

  if (eofFlag) {
    eofFlag = false;
    doNext();   // auto-advance like an iPod
    unlockAudio();
    return;
  }

  uint32_t t = audio->getAudioCurrentTime();
  uint32_t d = audio->getAudioFileDuration();
  lockState();
  elapsedSec = t;
  durationSec = d;
  unlockState();
  unlockAudio();
}

static void postCmd(AudioCmdType type, int a = 0, int b = 0, int c = 0,
                    const char *path = nullptr) {
  if (!cmdQueue) return;
  AudioCmd cmd = {};
  cmd.type = type;
  cmd.a = a; cmd.b = b; cmd.c = c;
  if (path) strncpy(cmd.path, path, sizeof(cmd.path) - 1);
  xQueueSend(cmdQueue, &cmd, 0);
}

void audio_player_scan_music_async() { postCmd(CMD_SCAN); }
void audio_player_play_index(int index) { postCmd(CMD_PLAY_INDEX, index); }
void audio_player_play_file(const char *path) { postCmd(CMD_PLAY_FILE, 0, 0, 0, path); }
void audio_player_play() { postCmd(CMD_PLAY); }
void audio_player_pause() { postCmd(CMD_PAUSE); }
void audio_player_toggle_play() { postCmd(CMD_TOGGLE); }
void audio_player_stop() {
  postCmd(CMD_STOP);
  for (int i = 0; i < 50; i++) {
    if (audio_player_state() == PLAY_STOPPED) break;
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}
void audio_player_next() { postCmd(CMD_NEXT); }
void audio_player_prev() { postCmd(CMD_PREV); }
void audio_player_set_volume(int vol) { postCmd(CMD_SET_VOL, constrain(vol, 0, AUDIO_MAX_VOLUME)); }
void audio_player_set_eq(int bass, int mid, int treble) { postCmd(CMD_SET_EQ, bass, mid, treble); }
void audio_player_set_bt_tx(bool en) {
  postCmd(CMD_SET_OUTPUT_SR, en ? 1 : 0);
  if (!audioTaskHandle) {
    // Before audio task starts (during boot), update flag directly.
    btTxOutput = en;
    return;
  }
  uint16_t wantDesc = en ? 8 : 32;
  for (int i = 0; i < 100; i++) {
    if (!audioObjectAlive || (btTxOutput == en && activeDmaDesc == wantDesc)) break;
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}
void audio_player_set_enabled(bool en) {
  postCmd(CMD_SET_ENABLED, en ? 1 : 0);
  // Wait until the audio task has actually created/destroyed the I2S object.
  // Important before starting Bluetooth, which needs the I2S peripheral.
  for (int i = 0; i < 100; i++) {
    bool got = audio_player_is_enabled();
    if (en ? (got && audioObjectAlive) : (!got && !audioObjectAlive)) break;
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

void audio_player_lock() { lockState(); }
void audio_player_unlock() { unlockState(); }

// ---------- getters (thread-safe) ----------
int audio_player_playlist_count() { lockState(); int n = (int)playlist.size(); unlockState(); return n; }
const std::vector<TrackInfo>& audio_player_playlist() { return playlist; } // caller holds lock
int audio_player_index() { lockState(); int v = currentIndex; unlockState(); return v; }

void audio_player_get_current_name(char *out, size_t outSize) {
  if (!out || outSize == 0) return;
  lockState();
  strncpy(out, currentNameBuf, outSize - 1);
  out[outSize - 1] = 0;
  unlockState();
}

void audio_player_get_current_path(char *out, size_t outSize) {
  if (!out || outSize == 0) return;
  lockState();
  if (currentIndex >= 0 && currentIndex < (int)playlist.size())
    strncpy(out, playlist[currentIndex].path, outSize - 1);
  else
    out[0] = 0;
  out[outSize - 1] = 0;
  unlockState();
}

const char* audio_player_current_name() {
  static char buf[MAX_NAME_LEN];
  audio_player_get_current_name(buf, sizeof(buf));
  return buf;
}

const char* audio_player_current_path() {
  static char buf[MAX_PATH_LEN];
  audio_player_get_current_path(buf, sizeof(buf));
  return buf;
}

PlayState audio_player_state() { lockState(); PlayState s = pstate; unlockState(); return s; }
bool audio_player_is_enabled() { lockState(); bool v = enabled; unlockState(); return v; }
int audio_player_get_volume() { lockState(); int v = volume; unlockState(); return v; }
int audio_player_get_eq_bass() { lockState(); int v = eqBass; unlockState(); return v; }
int audio_player_get_eq_mid() { lockState(); int v = eqMid; unlockState(); return v; }
int audio_player_get_eq_treble() { lockState(); int v = eqTreb; unlockState(); return v; }
uint32_t audio_player_elapsed_sec() { lockState(); uint32_t v = elapsedSec; unlockState(); return v; }
uint32_t audio_player_duration_sec() { lockState(); uint32_t v = durationSec; unlockState(); return v; }
float audio_player_progress() {
  lockState();
  float p = durationSec > 0 ? (float)elapsedSec / (float)durationSec : 0.0f;
  unlockState();
  if (p < 0.0f) p = 0.0f;
  if (p > 1.0f) p = 1.0f;
  return p;
}

void audio_player_scan_music() { audio_player_scan_music_async(); }

static void audioTaskFn(void *param) {
  (void)param;
  Serial.println("[Audio] Task started.");
  for (;;) {
    audio_player_loop();
    vTaskDelay(pdMS_TO_TICKS(1));
  }
}

void audio_player_start_task() {
  if (audioTaskHandle) return;
  // Core 0: keeps core 1 free for the library's FLAC decoder task (prio 2).
  // Priority 2 shares fairly with UiTask; the feeder only needs to keep the
  // library's 640KB input buffer filled.
  xTaskCreatePinnedToCore(audioTaskFn, "AudioTask", 8192, nullptr, 2, &audioTaskHandle, 0);
}

void audio_player_reinit_output() {
  // Called from UI task after BT stops: rebuild the ESP32-audioI2S object so
  // it reinitializes its I2S channel on our pins.
  audio_player_stop();
  lockAudio();
  destroyAudioLocked();
  createAudioLocked();
  unlockAudio();
  Serial.println("[Audio] I2S output reinitialized.");
}
