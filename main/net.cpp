// Setup portal parts adapted from https://github.com/sharkzor/spotifyesp (GPL-3.0).
#include "net.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>

#include "dhcpserver/dhcpserver.h"
#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "sdkconfig.h"

#include "web.h"

namespace net {
namespace {

const char* TAG = "net";
constexpr uint32_t PORTAL_MAGIC = 0x57495349;
constexpr int INITIAL_RETRIES = 8;
// An unused portal restarts after this long, to retry a saved network.
constexpr int64_t PORTAL_IDLE_US = 5LL * 60 * 1000 * 1000;

RTC_NOINIT_ATTR uint32_t portalRequest;
EventGroupHandle_t events;
constexpr int CONNECTED = BIT0;
constexpr int FAILED = BIT1;
std::atomic<int> retries{0};
std::atomic<bool> everConnected{false};

char apIp[16] = "192.168.4.1";
uint32_t apIpAddr = 0;  // network byte order
// The DHCP server keeps a pointer to this.
char captivePortalUri[32];

void wifiEvent(void*, esp_event_base_t base, int32_t id, void*) {
  if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
    esp_wifi_connect();
  } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
    if (!everConnected && ++retries >= INITIAL_RETRIES) {
      xEventGroupSetBits(events, FAILED);
      return;
    }
    esp_wifi_connect();
  } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
    everConnected = true;
    xEventGroupSetBits(events, CONNECTED);
  }
}

// Answers every A query with the access point address so that phones open the portal.
void dnsTask(void*) {
  int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
  if (sock < 0) {
    ESP_LOGE(TAG, "DNS socket failed");
    vTaskDelete(nullptr);
    return;
  }
  sockaddr_in addr = {};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(53);
  addr.sin_addr.s_addr = htonl(INADDR_ANY);
  if (bind(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
    ESP_LOGE(TAG, "DNS bind failed");
    close(sock);
    vTaskDelete(nullptr);
    return;
  }

  uint8_t buf[512];
  while (true) {
    sockaddr_in from = {};
    socklen_t fromLen = sizeof(from);
    int n = recvfrom(sock, buf, sizeof(buf) - 16, 0,
                     reinterpret_cast<sockaddr*>(&from), &fromLen);
    if (n < 12 || (buf[2] & 0x80) || buf[5] != 1) continue;  // not a single query

    int pos = 12;
    while (pos < n && buf[pos] != 0 && (buf[pos] & 0xC0) == 0) pos += buf[pos] + 1;
    if (pos + 5 > n || buf[pos] != 0) continue;
    int questionEnd = pos + 5;
    uint16_t qtype = (buf[pos + 1] << 8) | buf[pos + 2];
    bool answer = qtype == 1;  // A record; other types get an empty answer

    buf[2] = 0x80 | (buf[2] & 0x01);  // response, copy recursion desired
    buf[3] = 0x80;                    // recursion available, no error
    buf[4] = 0; buf[5] = 1;           // one question
    buf[6] = 0; buf[7] = answer ? 1 : 0;
    buf[8] = buf[9] = buf[10] = buf[11] = 0;
    int len = questionEnd;
    if (answer) {
      const uint8_t head[] = {0xC0, 0x0C, 0x00, 0x01, 0x00, 0x01,
                              0x00, 0x00, 0x00, 0x1E, 0x00, 0x04};
      memcpy(buf + len, head, sizeof(head));
      len += sizeof(head);
      memcpy(buf + len, &apIpAddr, 4);
      len += 4;
    }
    sendto(sock, buf, len, 0, reinterpret_cast<sockaddr*>(&from), fromLen);
  }
}

void buttonTask(void* arg) {
  auto pin = static_cast<gpio_num_t>(reinterpret_cast<intptr_t>(arg));
  gpio_config_t io = {};
  io.pin_bit_mask = 1ULL << pin;
  io.mode = GPIO_MODE_INPUT;
  io.pull_up_en = GPIO_PULLUP_ENABLE;
  gpio_config(&io);

  int heldMs = 0;
  bool announced = false;
  while (true) {
    vTaskDelay(pdMS_TO_TICKS(100));
    if (gpio_get_level(pin) == 0) {
      heldMs += 100;
      if (heldMs >= 3000 && !announced) {
        announced = true;
        ESP_LOGI(TAG, "Release the button to start WiFi setup");
      }
    } else {
      // Restart on release: holding BOOT while the chip resets enters flash mode.
      if (heldMs >= 3000) restartIntoPortal();
      heldMs = 0;
      announced = false;
    }
  }
}

}  // namespace

bool connect(const settings::Settings& s) {
  events = xEventGroupCreate();
  esp_netif_create_default_wifi_sta();
  wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_wifi_init(&cfg));
  ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifiEvent, nullptr));
  ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifiEvent, nullptr));

  wifi_config_t wc = {};
  // A 32-character SSID fills the field without a terminator.
  memcpy(wc.sta.ssid, s.ssid.data(), std::min(s.ssid.size(), sizeof(wc.sta.ssid)));
  memcpy(wc.sta.password, s.password.data(),
         std::min(s.password.size(), sizeof(wc.sta.password)));
  ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
  ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
  ESP_ERROR_CHECK(esp_wifi_start());
  esp_wifi_set_ps(WIFI_PS_NONE);

  EventBits_t bits = xEventGroupWaitBits(events, CONNECTED | FAILED, pdFALSE, pdFALSE,
                                         pdMS_TO_TICKS(45000));
  return bits & CONNECTED;
}

void runPortal(const settings::Settings& s) {
  esp_netif_t* ap = esp_netif_create_default_wifi_ap();
  esp_netif_create_default_wifi_sta();

  esp_netif_ip_info_t ipInfo;
  if (esp_netif_get_ip_info(ap, &ipInfo) == ESP_OK) {
    apIpAddr = ipInfo.ip.addr;
    inet_ntoa_r(ipInfo.ip, apIp, sizeof(apIp));
  }

  // Configure the DHCP server before the access point starts it: clients get the
  // portal address as DNS server and as captive portal URI. Don't stop the server
  // here, a stopped server is not started by the access point.
  esp_netif_dns_info_t dns = {};
  dns.ip.type = IPADDR_TYPE_V4;
  dns.ip.u_addr.ip4.addr = apIpAddr;
  dhcps_offer_t offerDns = OFFER_DNS;
  snprintf(captivePortalUri, sizeof(captivePortalUri), "http://%s", apIp);
  ESP_ERROR_CHECK_WITHOUT_ABORT(esp_netif_dhcps_option(
      ap, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER, &offerDns, sizeof(offerDns)));
  ESP_ERROR_CHECK_WITHOUT_ABORT(esp_netif_set_dns_info(ap, ESP_NETIF_DNS_MAIN, &dns));
  ESP_ERROR_CHECK_WITHOUT_ABORT(esp_netif_dhcps_option(
      ap, ESP_NETIF_OP_SET, ESP_NETIF_CAPTIVEPORTAL_URI, captivePortalUri,
      strlen(captivePortalUri)));

  wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_wifi_init(&cfg));
  ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));

  uint8_t mac[6] = {};
  esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
  wifi_config_t apCfg = {};
  int ssidLen = snprintf(reinterpret_cast<char*>(apCfg.ap.ssid), sizeof(apCfg.ap.ssid),
                         "Streamer-Setup-%02X%02X", mac[4], mac[5]);
  apCfg.ap.ssid_len = ssidLen;
  apCfg.ap.channel = 1;
  apCfg.ap.authmode = WIFI_AUTH_OPEN;
  apCfg.ap.max_connection = 4;
  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
  ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &apCfg));
  ESP_ERROR_CHECK(esp_wifi_start());
  ESP_LOGI(TAG, "Setup network '%s' open, page at http://%s/",
           reinterpret_cast<char*>(apCfg.ap.ssid), apIp);

  web::start(s, true);
  xTaskCreate(dnsTask, "dns", 4096, nullptr, 5, nullptr);

  while (true) {
    vTaskDelay(pdMS_TO_TICKS(5000));
    if (!s.ssid.empty() && esp_timer_get_time() - web::lastRequestUs() > PORTAL_IDLE_US) {
      esp_restart();
    }
  }
}

void restartIntoPortal() {
  portalRequest = PORTAL_MAGIC;
  esp_restart();
}

bool consumePortalRequest() {
  bool requested = portalRequest == PORTAL_MAGIC;
  portalRequest = 0;
  return requested;
}

void watchButton(int gpio) {
  if (gpio < 0) return;
  xTaskCreatePinnedToCoreWithCaps(buttonTask, "button", 4096,
                                  reinterpret_cast<void*>(static_cast<intptr_t>(gpio)), 1,
                                  nullptr, 0, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

}  // namespace net
