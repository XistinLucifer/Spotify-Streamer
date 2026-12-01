// Adapted from https://github.com/sharkzor/spotifyesp (GPL-3.0).
#include "receiver.h"

#include <atomic>
#include <cstring>
#include <map>
#include <memory>
#include <string>

#include <CSpotContext.h>
#include <LoginBlob.h>
#include <MDNSService.h>
#include <SpircHandler.h>

#include "BellHTTPServer.h"
#include "BellLogger.h"
#include "BellUtils.h"
#include "Logger.h"
#include "civetweb.h"

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"

#include "player.h"

namespace receiver {
namespace {

[[maybe_unused]] const char* TAG = "receiver";
settings::Settings config;

// A different Spotify account picked this device while another login is active. The new
// login survives the restart in RTC memory and is used instead of waiting for the phone.
struct PendingLogin {
  uint32_t magic;
  int authType;
  uint16_t dataLen;
  char username[96];
  uint8_t data[1024];
};
static constexpr uint32_t PENDING_LOGIN_MAGIC = 0x4C4F4731;
static RTC_NOINIT_ATTR PendingLogin pendingLogin;
static std::atomic<bool> receiverRunning{false};

class CSpotTask {
 public:
  static void entry(void*) {
    CSpotTask().runTask();
    vTaskDelete(nullptr);
  }

  void runTask() {
    std::atomic<bool> gotBlob = false;

    auto blob = std::make_shared<cspot::LoginBlob>(config.deviceName);

    std::shared_ptr<bell::BellHTTPServer> server =
        std::make_shared<bell::BellHTTPServer>(8080);
    server->registerGet(
        "/spotify_info", [server, blob](struct mg_connection* conn) {
          return server->makeJsonResponse(blob->buildZeroconfInfo());
        });
    server->registerPost(
        "/spotify_info", [server, blob, &gotBlob](struct mg_connection* conn) {
          nlohmann::json obj;
          obj["status"] = 101;
          obj["spotifyError"] = 0;
          obj["statusString"] = "ERROR-OK";

          std::string body = "";
          auto requestInfo = mg_get_request_info(conn);
          if (requestInfo->content_length > 0) {
            size_t total = requestInfo->content_length;
            body.resize(total);
            size_t got = 0;
            while (got < total) {
              int n = mg_read(conn, body.data() + got, total - got);
              if (n <= 0) break;
              got += n;
            }
            body.resize(got);

            mg_header hd[16];
            int num = mg_split_form_urlencoded(body.data(), hd, 16);
            std::map<std::string, std::string> queryMap;
            for (int i = 0; i < num; i++) {
              queryMap[hd[i].name] = hd[i].value;
            }
            BELL_LOG(info, "cspot", "Login POST: %d bytes, %d fields", (int)got,
                     num);

            try {
              std::string prevUser = blob->username;
              auto prevData = blob->authData;
              int prevType = blob->authType;
              blob->loadZeroconfQuery(queryMap);
              if (receiverRunning) {
                if (blob->username == prevUser) {
                  // Same account asking again: keep the running session untouched.
                  blob->authData = prevData;
                  blob->authType = prevType;
                } else if (blob->username.size() < sizeof(pendingLogin.username) &&
                           blob->authData.size() <= sizeof(pendingLogin.data)) {
                  BELL_LOG(info, "cspot", "New account '%s', switching login",
                           blob->username.c_str());
                  pendingLogin.magic = PENDING_LOGIN_MAGIC;
                  pendingLogin.authType = blob->authType;
                  pendingLogin.dataLen = blob->authData.size();
                  memcpy(pendingLogin.username, blob->username.c_str(),
                         blob->username.size() + 1);
                  memcpy(pendingLogin.data, blob->authData.data(),
                         blob->authData.size());
                  settings::clearLogin();
                  esp_timer_handle_t timer;
                  esp_timer_create_args_t args = {};
                  args.callback = [](void*) { esp_restart(); };
                  args.name = "login_switch";
                  if (esp_timer_create(&args, &timer) == ESP_OK) {
                    esp_timer_start_once(timer, 1000 * 1000);
                  }
                }
              }
              gotBlob = true;
            } catch (const std::exception& e) {
              BELL_LOG(error, "cspot", "Login failed: %s", e.what());
              obj["status"] = 303;
              obj["statusString"] = "ERROR-INVALID-ARGUMENTS";
            }
          }

          return server->makeJsonResponse(obj.dump());
        });
    MDNSService::registerService(
        blob->getDeviceName(), "_spotify-connect", "_tcp", "", 8080,
        {{"VERSION", "1.0"}, {"CPath", "/spotify_info"}, {"Stack", "SP"}});

    // A login saved by an earlier session lets the board sign in without the phone.
    settings::Login saved;
    bool usingSavedLogin = settings::loadLogin(saved);
    if (usingSavedLogin) {
      blob->username = saved.username;
      blob->authData = saved.credentials;
      blob->authType =
          AuthenticationType_AUTHENTICATION_STORED_SPOTIFY_CREDENTIALS;
      gotBlob = true;
      BELL_LOG(info, "cspot", "Using saved Spotify login");
    }

    if (pendingLogin.magic == PENDING_LOGIN_MAGIC && pendingLogin.dataLen <= sizeof(pendingLogin.data)) {
      pendingLogin.username[sizeof(pendingLogin.username) - 1] = 0;
      blob->username = pendingLogin.username;
      blob->authType = pendingLogin.authType;
      blob->authData.assign(pendingLogin.data, pendingLogin.data + pendingLogin.dataLen);
      usingSavedLogin = false;
      gotBlob = true;
      BELL_LOG(info, "cspot", "Using the login of the account that just connected");
    }
    pendingLogin.magic = 0;

    while (!gotBlob) {
      BELL_SLEEP_MS(1000);
      BELL_LOG(info, "cspot", "Waiting for spotify app to connect...");
    }

    BELL_LOG(info, "cspot", "Got blob!");
    auto ctx = cspot::Context::createFromBlob(blob);
    // 0..65535; PlaybackState reports this to the Spotify app.
    ctx->config.volume = config.startVolume * 65535 / 100;
    ctx->config.audioFormat =
        config.bitrate == 96    ? AudioFormat_OGG_VORBIS_96
        : config.bitrate == 160 ? AudioFormat_OGG_VORBIS_160
                             : AudioFormat_OGG_VORBIS_320;
    CSPOT_LOG(info, "Streaming quality: %u kbps", (unsigned)config.bitrate);
    CSPOT_LOG(info, "Creating player");
    bool connected = false;
    for (int attempt = 0; attempt < 5 && !connected; attempt++) {
      try {
        ctx->session->connectWithRandomAp();
        connected = true;
      } catch (const std::exception& e) {
        BELL_LOG(error, "cspot", "AP connect failed (%d): %s", attempt, e.what());
        BELL_SLEEP_MS(1000);
      }
    }
    if (!connected) {
      esp_restart();
    }
    try {
      ctx->config.authData = ctx->session->authenticate(blob);
    } catch (const std::exception& e) {
      BELL_LOG(error, "cspot", "Authenticate failed: %s", e.what());
      esp_restart();
    }

    if (ctx->config.authData.empty() && usingSavedLogin) {
      // Spotify refused the saved credentials; wait for the phone after the restart.
      BELL_LOG(error, "cspot", "Saved login rejected, forgetting it");
      settings::clearLogin();
      esp_restart();
    }

    if (ctx->config.authData.size() > 0) {
      if (!usingSavedLogin || ctx->config.authData != saved.credentials) {
        settings::Login fresh{blob->username, ctx->config.authData};
        if (!settings::saveLogin(fresh)) {
          BELL_LOG(error, "cspot", "Could not save the Spotify login");
        }
      }
      auto handler = std::make_shared<cspot::SpircHandler>(ctx);
      player::attach(handler);
      receiverRunning = true;
      ctx->session->startTask();

      while (true) {
        ctx->session->handlePacket();
      }
    }
  }
};


}  // namespace

void start(const settings::Settings& s) {
  config = s;
  bell::setDefaultLogger();
  BaseType_t created = xTaskCreatePinnedToCoreWithCaps(
      CSpotTask::entry, "cspot", 32 * 1024, nullptr, 5, nullptr, 1,
      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  ESP_ERROR_CHECK(created == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
}

}  // namespace receiver
