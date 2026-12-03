#include "settings.h"

#include <functional>
#include <set>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"

namespace settings {
namespace {

const char* NS = "streamer";
constexpr size_t MAX_LOGIN_BYTES = 1024;

void getStr(nvs_handle_t h, const char* key, std::string& out) {
  size_t len = 0;
  if (nvs_get_str(h, key, nullptr, &len) != ESP_OK || len == 0) return;
  std::string tmp(len, '\0');
  if (nvs_get_str(h, key, tmp.data(), &len) != ESP_OK) return;
  tmp.resize(len - 1);
  out = tmp;
}

void getInt(nvs_handle_t h, const char* key, int& out) {
  int32_t v;
  if (nvs_get_i32(h, key, &v) == ESP_OK) out = v;
}

// Flash access disables the cache, which needs a stack in internal RAM. cspot's tasks
// run on PSRAM stacks, so their NVS access goes through a short-lived helper task.
bool onInternalStack(std::function<void()> fn) {
  struct Job {
    std::function<void()> fn;
    TaskHandle_t waiter;
  } job{std::move(fn), xTaskGetCurrentTaskHandle()};
  BaseType_t created = xTaskCreate(
      [](void* arg) {
        auto* j = static_cast<Job*>(arg);
        j->fn();
        xTaskNotifyGive(j->waiter);
        vTaskDelete(nullptr);
      },
      "nvs_job", 4096, &job, 5, nullptr);
  if (created != pdPASS) return false;
  ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
  return true;
}

bool printable(const std::string& s) {
  for (unsigned char c : s) {
    if (c < 0x20 || c == 0x7f) return false;
  }
  return true;
}

}  // namespace

void load(Settings& s) {
  nvs_handle_t h;
  if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return;
  getStr(h, "ssid", s.ssid);
  getStr(h, "pass", s.password);
  getStr(h, "name", s.deviceName);
  getStr(h, "eq", s.eq);
  getInt(h, "kbps", s.bitrate);
  getInt(h, "bclk", s.bclk);
  getInt(h, "lrck", s.lrck);
  getInt(h, "dout", s.dout);
  getInt(h, "mclk", s.mclk);
  getInt(h, "bits", s.bits);
  getInt(h, "bufkb", s.bufferKb);
  getInt(h, "startvol", s.startVolume);
  getInt(h, "channels", s.channels);
  int v = s.msbFormat;
  getInt(h, "msb", v);
  s.msbFormat = v != 0;
  v = s.fixedVolume;
  getInt(h, "fixvol", v);
  s.fixedVolume = v != 0;
  v = static_cast<int>(s.trimDb * 10);
  getInt(h, "trim10", v);
  s.trimDb = v / 10.0f;
  nvs_close(h);

  if (!validate(s).empty()) {
    // Never boot with unusable values: keep the network, reset the rest.
    Settings defaults;
    defaults.ssid = s.ssid;
    defaults.password = s.password;
    s = defaults;
  }
}

bool save(const Settings& s) {
  nvs_handle_t h;
  if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return false;
  esp_err_t err = ESP_OK;
  auto str = [&](const char* k, const std::string& v) {
    if (err == ESP_OK) err = nvs_set_str(h, k, v.c_str());
  };
  auto num = [&](const char* k, int v) {
    if (err == ESP_OK) err = nvs_set_i32(h, k, v);
  };
  str("ssid", s.ssid);
  str("pass", s.password);
  str("name", s.deviceName);
  str("eq", s.eq);
  num("kbps", s.bitrate);
  num("bclk", s.bclk);
  num("lrck", s.lrck);
  num("dout", s.dout);
  num("mclk", s.mclk);
  num("bits", s.bits);
  num("bufkb", s.bufferKb);
  num("startvol", s.startVolume);
  num("channels", s.channels);
  num("msb", s.msbFormat);
  num("fixvol", s.fixedVolume);
  num("trim10", static_cast<int>(s.trimDb * 10));
  if (err == ESP_OK) err = nvs_commit(h);
  nvs_close(h);
  return err == ESP_OK;
}

std::string validate(const Settings& s) {
  // GPIOs available for output on the S3-N16R8; exclude flash/PSRAM and
  // strapping pins, plus the default USB and serial-console pins.
  static const std::set<int> usable = {2,  4,  5,  6,  7,  8,  9,  10, 11,
                                       12, 13, 14, 15, 16, 17, 18, 21, 38,
                                       39, 40, 41, 42, 47, 48};
  if (!usable.count(s.bclk) || !usable.count(s.lrck) || !usable.count(s.dout)) {
    return "I2S pins must be available S3-N16R8 output GPIOs";
  }
  if (s.bclk == s.lrck || s.bclk == s.dout || s.lrck == s.dout) {
    return "I2S pins must differ";
  }
  if (s.mclk != -1 && s.mclk != 0) return "MCLK must be -1 (off) or 0";
  if (s.bits != 16 && s.bits != 32) return "Bits must be 16 or 32";
  if (s.bitrate != 96 && s.bitrate != 160 && s.bitrate != 320) return "Bad bitrate";
  if (s.bufferKb < 128 || s.bufferKb > 2048) return "Buffer must be 128 to 2048 KB";
  if (s.startVolume < 0 || s.startVolume > 100) return "Start volume must be 0 to 100";
  if (!(s.trimDb >= -24.0f && s.trimDb <= 0.0f)) return "Trim must be -24 to 0 dB";
  if (s.channels < 0 || s.channels > 2) return "Bad channel mode";
  if (s.deviceName.empty() || s.deviceName.size() > 32 || !printable(s.deviceName)) {
    return "Device name must be 1 to 32 characters";
  }
  if (s.ssid.size() > 32) return "WiFi name is too long";
  if (!s.password.empty() && (s.password.size() < 8 || s.password.size() > 63)) {
    return "WiFi password must be 8 to 63 characters";
  }
  return "";
}

bool loadLogin(Login& out) {
  bool ok = false;
  onInternalStack([&] {
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return;
    std::string user;
    getStr(h, "spuser", user);
    size_t len = 0;
    if (!user.empty() && nvs_get_blob(h, "spauth", nullptr, &len) == ESP_OK &&
        len > 0 && len <= MAX_LOGIN_BYTES) {
      std::vector<uint8_t> creds(len);
      if (nvs_get_blob(h, "spauth", creds.data(), &len) == ESP_OK) {
        out.username = user;
        out.credentials = std::move(creds);
        ok = true;
      }
    }
    nvs_close(h);
  });
  return ok;
}

bool loadSpotifyUsername(std::string& out) {
  out.clear();
  bool ok = false;
  onInternalStack([&] {
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return;
    getStr(h, "spuser", out);
    ok = !out.empty();
    nvs_close(h);
  });
  return ok;
}

bool saveLogin(const Login& login) {
  if (login.username.empty() || login.credentials.empty() ||
      login.credentials.size() > MAX_LOGIN_BYTES) {
    return false;
  }
  esp_err_t err = ESP_FAIL;
  onInternalStack([&] {
    nvs_handle_t h;
    err = nvs_open(NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return;
    err = nvs_set_str(h, "spuser", login.username.c_str());
    if (err == ESP_OK) {
      err = nvs_set_blob(h, "spauth", login.credentials.data(),
                         login.credentials.size());
    }
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
  });
  return err == ESP_OK;
}

void clearLogin() {
  onInternalStack([] {
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_erase_key(h, "spuser");
    nvs_erase_key(h, "spauth");
    nvs_commit(h);
    nvs_close(h);
  });
}

}  // namespace settings
