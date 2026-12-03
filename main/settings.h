#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace settings {

struct Settings {
  // Network
  std::string ssid;
  std::string password;
  // Spotify
  std::string deviceName = "ESP32 Streamer";
  int bitrate = 320;
  // DAC wiring and format (applied at boot)
  int bclk = 18;
  int lrck = 21;
  int dout = 17;
  int mclk = -1;       // -1 = off; the ESP32 can only output it on GPIO0
  int bits = 32;       // 32 or 16
  bool msbFormat = false;  // false = Philips I2S, true = left justified
  int bufferKb = 1024;
  // Playback (applied immediately)
  bool fixedVolume = false;
  int startVolume = 50;  // percent, reported to Spotify at connect
  float trimDb = 0.0f;
  int channels = 0;  // dsp::Channels
  std::string eq = "0;0";
};

void load(Settings& out);
bool save(const Settings& s);
// Returns an empty string when valid, otherwise what is wrong.
std::string validate(const Settings& s);

// Reusable Spotify credentials, so the board signs in again after a reboot.
struct Login {
  std::string username;
  std::vector<uint8_t> credentials;
};
// These are safe to call from tasks whose stack is in PSRAM.
bool loadLogin(Login& out);
bool saveLogin(const Login& login);
void clearLogin();
bool loadSpotifyUsername(std::string& out);

}  // namespace settings
