#include <cctype>
#include <string>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "mdns.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

#include "net.h"
#include "player.h"
#include "receiver.h"
#include "settings.h"
#include "web.h"

static const char* TAG = "streamer";

// "Living Room" becomes living-room, reachable as living-room.local.
static std::string hostName(const std::string& name) {
  std::string host;
  for (unsigned char c : name) {
    if (c < 128 && isalnum(c)) {
      host += static_cast<char>(tolower(c));
    } else if (!host.empty() && host.back() != '-') {
      host += '-';
    }
  }
  while (!host.empty() && host.back() == '-') host.pop_back();
  return host.empty() ? "streamer" : host;
}

extern "C" void app_main(void) {
  ESP_LOGI(TAG, "Reset reason: %d", static_cast<int>(esp_reset_reason()));
  esp_err_t err = nvs_flash_init();
  if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    ESP_ERROR_CHECK(nvs_flash_erase());
    err = nvs_flash_init();
  }
  ESP_ERROR_CHECK(err);

  settings::Settings s;
  settings::load(s);

  ESP_ERROR_CHECK(esp_netif_init());
  ESP_ERROR_CHECK(esp_event_loop_create_default());

  if (net::consumePortalRequest() || s.ssid.empty()) net::runPortal(s);
  // GPIO0 is the BOOT button, unless it carries MCLK.
  const int button = s.mclk == 0 ? -1 : CONFIG_STREAMER_BUTTON_GPIO;
  if (!net::connect(s)) {
    ESP_LOGE(TAG, "Could not join '%s', starting setup", s.ssid.c_str());
    net::restartIntoPortal();
  }
  net::watchButton(button);

  ESP_ERROR_CHECK(mdns_init());
  const std::string host = hostName(s.deviceName);
  mdns_hostname_set(host.c_str());
  mdns_instance_name_set(s.deviceName.c_str());
  mdns_service_add(nullptr, "_http", "_tcp", 80, nullptr, 0);
  ESP_LOGI(TAG, "Config page: http://%s.local/", host.c_str());

  player::init(s);
  web::start(s, false);
  receiver::start(s);
}
