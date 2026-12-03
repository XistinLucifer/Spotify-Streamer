#include "web.h"

#include <atomic>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nlohmann/json.hpp"

#include "audio/Equalizer.h"
#include "player.h"

extern const char index_html_start[] asm("_binary_index_html_start");
extern const char index_html_end[] asm("_binary_index_html_end");

namespace web {
namespace {

using json = nlohmann::json;
const char* TAG = "web";
constexpr size_t MAX_BODY = 2048;

settings::Settings current;
// What the running firmware was started with, to tell when a restart is needed.
settings::Settings booted;
bool portalMode = false;
std::atomic<int64_t> lastRequest{0};

void restartSoon() {
  esp_timer_create_args_t args = {};
  args.callback = [](void*) { esp_restart(); };
  args.name = "web_restart";
  esp_timer_handle_t timer;
  if (esp_timer_create(&args, &timer) == ESP_OK) {
    esp_timer_start_once(timer, 1500 * 1000);
  }
}

bool needsRestart() {
  const auto& a = current;
  const auto& b = booted;
  return a.ssid != b.ssid || a.password != b.password || a.deviceName != b.deviceName ||
         a.bitrate != b.bitrate || a.bclk != b.bclk || a.lrck != b.lrck ||
         a.dout != b.dout || a.mclk != b.mclk || a.bits != b.bits ||
         a.msbFormat != b.msbFormat || a.bufferKb != b.bufferKb ||
         a.startVolume != b.startVolume;
}

esp_err_t sendText(httpd_req_t* req, const char* status, const std::string& text) {
  httpd_resp_set_status(req, status);
  httpd_resp_set_type(req, "text/plain");
  return httpd_resp_send(req, text.c_str(), text.size());
}

esp_err_t sendJson(httpd_req_t* req, const json& j) {
  std::string text = j.dump(-1, ' ', false, json::error_handler_t::replace);
  httpd_resp_set_type(req, "application/json");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  return httpd_resp_send(req, text.c_str(), text.size());
}

// A custom header forces a CORS preflight, which cross-site requests fail.
bool fromOurPage(httpd_req_t* req) {
  char value[16];
  return httpd_req_get_hdr_value_str(req, "X-Requested-With", value, sizeof(value)) ==
             ESP_OK &&
         strcmp(value, "streamer") == 0;
}

esp_err_t rootGet(httpd_req_t* req) {
  lastRequest = esp_timer_get_time();
  httpd_resp_set_type(req, "text/html; charset=utf-8");
  httpd_resp_set_hdr(req, "Cache-Control", "no-store");
  // The embedded text file ends with a NUL that is not part of the page.
  return httpd_resp_send(req, index_html_start, index_html_end - index_html_start - 1);
}

esp_err_t stateGet(httpd_req_t* req) {
  lastRequest = esp_timer_get_time();
  const auto& s = current;
  json j;
  j["portal"] = portalMode;
  j["restartNeeded"] = !portalMode && needsRestart();
  std::string spotifyUsername;
  settings::loadSpotifyUsername(spotifyUsername);
  j["spotifyUsername"] = spotifyUsername;
  j["settings"] = {{"ssid", s.ssid},
                   {"hasPassword", !s.password.empty()},
                   {"deviceName", s.deviceName},
                   {"bitrate", s.bitrate},
                   {"bclk", s.bclk},
                   {"lrck", s.lrck},
                   {"dout", s.dout},
                   {"mclk", s.mclk},
                   {"bits", s.bits},
                   {"msbFormat", s.msbFormat},
                   {"bufferKb", s.bufferKb},
                   {"fixedVolume", s.fixedVolume},
                   {"startVolume", s.startVolume},
                   {"trimDb", s.trimDb},
                   {"channels", s.channels},
                   {"eq", s.eq}};
  const auto p = player::status();
  j["status"] = {{"playing", p.playing},
                 {"buffer", p.bufferPercent},
                 {"underruns", p.underruns},
                 {"clipped", p.clipped},
                 {"volume", p.volumePercent},
                 {"trackTitle", p.trackTitle},
                 {"artist", p.artist},
                 {"heap", heap_caps_get_free_size(MALLOC_CAP_INTERNAL)},
                 {"psram", heap_caps_get_free_size(MALLOC_CAP_SPIRAM)}};
  return sendJson(req, j);
}

esp_err_t scanGet(httpd_req_t* req) {
  lastRequest = esp_timer_get_time();
  json names = json::array();
  // Scanning interrupts the stream, so it is only offered in portal mode.
  wifi_scan_config_t cfg = {};
  if (portalMode && esp_wifi_scan_start(&cfg, true) == ESP_OK) {
    uint16_t count = 20;
    std::vector<wifi_ap_record_t> records(count);
    if (esp_wifi_scan_get_ap_records(&count, records.data()) == ESP_OK) {
      std::set<std::string> seen;
      for (int i = 0; i < count; i++) {
        std::string name(reinterpret_cast<char*>(records[i].ssid));
        if (!name.empty() && seen.insert(name).second) names.push_back(name);
      }
    }
  }
  return sendJson(req, names);
}

esp_err_t settingsPost(httpd_req_t* req) {
  lastRequest = esp_timer_get_time();
  if (!fromOurPage(req)) return sendText(req, "403 Forbidden", "Forbidden");
  if (req->content_len == 0 || req->content_len > MAX_BODY) {
    return sendText(req, "400 Bad Request", "Invalid request");
  }
  std::string body(req->content_len, '\0');
  size_t got = 0;
  while (got < body.size()) {
    int n = httpd_req_recv(req, body.data() + got, body.size() - got);
    if (n <= 0) return ESP_FAIL;
    got += n;
  }

  settings::Settings s = current;
  try {
    json j = json::parse(body);
    s.ssid = j.value("ssid", s.ssid);
    // An empty password field keeps the saved one for the same network.
    std::string password = j.value("password", std::string());
    if (!password.empty() || s.ssid != current.ssid) s.password = password;
    s.deviceName = j.value("deviceName", s.deviceName);
    s.bitrate = j.value("bitrate", s.bitrate);
    s.bclk = j.value("bclk", s.bclk);
    s.lrck = j.value("lrck", s.lrck);
    s.dout = j.value("dout", s.dout);
    s.mclk = j.value("mclk", s.mclk);
    s.bits = j.value("bits", s.bits);
    s.msbFormat = j.value("msbFormat", s.msbFormat);
    s.bufferKb = j.value("bufferKb", s.bufferKb);
    s.fixedVolume = j.value("fixedVolume", s.fixedVolume);
    s.startVolume = j.value("startVolume", s.startVolume);
    s.trimDb = j.value("trimDb", s.trimDb);
    s.channels = j.value("channels", s.channels);
    s.eq = j.value("eq", s.eq);
  } catch (const std::exception&) {
    return sendText(req, "400 Bad Request", "Invalid settings");
  }

  std::string problem = settings::validate(s);
  eq::Config eqConfig;
  if (problem.empty() && !eq::parse(s.eq, eqConfig)) problem = "Invalid equalizer";
  if (problem.empty() && portalMode && s.ssid.empty()) problem = "Enter a WiFi network";
  if (!problem.empty()) return sendText(req, "400 Bad Request", problem);
  s.eq = eq::serialize(eqConfig);

  if (!settings::save(s)) {
    return sendText(req, "500 Internal Server Error", "Could not save");
  }
  current = s;
  if (portalMode) {
    restartSoon();
    return sendText(req, "200 OK", "Saved. Restarting and joining your WiFi.");
  }
  player::apply(s);
  return sendText(req, "200 OK",
                  needsRestart() ? "Saved. Restart to apply all changes." : "Saved and applied.");
}

esp_err_t actionPost(httpd_req_t* req) {
  lastRequest = esp_timer_get_time();
  if (!fromOurPage(req)) return sendText(req, "403 Forbidden", "Forbidden");
  const bool forget = strcmp(req->uri, "/api/forget") == 0;
  if (forget) settings::clearLogin();
  restartSoon();
  return sendText(req, "200 OK", forget ? "Login removed. Restarting." : "Restarting.");
}

esp_err_t redirect(httpd_req_t* req, httpd_err_code_t) {
  httpd_resp_set_status(req, "302 Found");
  httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
  return httpd_resp_send(req, nullptr, 0);
}

}  // namespace

int64_t lastRequestUs() { return lastRequest; }

void start(const settings::Settings& s, bool portal) {
  current = s;
  booted = s;
  portalMode = portal;

  httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
  cfg.stack_size = 8192;
  cfg.max_open_sockets = 3;
  cfg.max_uri_handlers = 8;
  cfg.lru_purge_enable = true;
  httpd_handle_t server = nullptr;
  if (httpd_start(&server, &cfg) != ESP_OK) {
    ESP_LOGE(TAG, "Could not start the web server");
    return;
  }
  const httpd_uri_t routes[] = {
      {"/", HTTP_GET, rootGet, nullptr},
      {"/api/state", HTTP_GET, stateGet, nullptr},
      {"/api/scan", HTTP_GET, scanGet, nullptr},
      {"/api/settings", HTTP_POST, settingsPost, nullptr},
      {"/api/restart", HTTP_POST, actionPost, nullptr},
      {"/api/forget", HTTP_POST, actionPost, nullptr},
  };
  for (const auto& r : routes) httpd_register_uri_handler(server, &r);
  if (portal) httpd_register_err_handler(server, HTTPD_404_NOT_FOUND, redirect);
}

}  // namespace web
