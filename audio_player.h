#pragma once
#include <Arduino.h>
#include <vector>
#include "config.h"
#include "storage.h"

void audio_player_init();
void audio_player_start_task();   // creates audio task (FreeRTOS)
void audio_player_reinit_output(); // call after BT stops (I2S reinit)
void audio_player_loop();         // process commands + decode (called by audio task)

// Commands (thread-safe, can be called from UI task)
void audio_player_scan_music_async();
void audio_player_scan_music(); // compat alias
void audio_player_play_index(int index);
// Play a file by its full SD path. The play queue becomes the list of audio
// files in the same folder, so next/prev stay inside that folder.
void audio_player_play_file(const char *path);
void audio_player_play();
void audio_player_pause();
void audio_player_toggle_play();
void audio_player_stop();
void audio_player_next();
void audio_player_prev();
void audio_player_set_volume(int vol); // 0-21
void audio_player_set_eq(int bass, int mid, int treble);
void audio_player_set_enabled(bool en);
void audio_player_set_bt_tx(bool en); // resample to 44.1kHz + route PCM to BT TX

// State getters (thread-safe snapshots)
const std::vector<TrackInfo>& audio_player_playlist(); // use with lock/unlock
void audio_player_lock();
void audio_player_unlock();
int  audio_player_playlist_count();
int  audio_player_index();
void audio_player_get_current_name(char *out, size_t outSize);
void audio_player_get_current_path(char *out, size_t outSize);
const char* audio_player_current_name(); // legacy/simple (mutex-protected copy)
const char* audio_player_current_path();
PlayState audio_player_state();
bool audio_player_is_enabled();
int  audio_player_get_volume();
int  audio_player_get_eq_bass();
int  audio_player_get_eq_mid();
int  audio_player_get_eq_treble();
uint32_t audio_player_elapsed_sec();
uint32_t audio_player_duration_sec();
float audio_player_progress();
