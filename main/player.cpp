#include "player.h"

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <variant>

#include "SpircHandler.h"
#include "TrackPlayer.h"

#include "driver/i2s_std.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"

#include "audio/dsp.h"
#include "audio/pcm_buffer.h"

namespace player {
namespace {

const char* TAG = "player";
constexpr size_t FRAMES = 480;  // one DMA descriptor, 10.9 ms
constexpr int DMA_DESCRIPTORS = 6;
constexpr size_t PREFILL_BYTES = 64 * 1024;  // about 190 ms

i2s_chan_handle_t tx;
int outBits = 32;
PcmBuffer* buffer = nullptr;
dsp::Processor processor;
std::shared_ptr<cspot::SpircHandler> handler;
std::mutex trackInfoMutex;
std::string trackTitle;
std::string trackArtist;

std::atomic<bool> paused{true};
std::atomic<bool> playlistEnd{false};
std::atomic<bool> refill{true};
std::atomic<bool> fixedVolume{false};
std::atomic<uint32_t> volume{32768};
std::atomic<unsigned> underruns{0};

int32_t input[FRAMES * 2];
int32_t output[FRAMES * 2];

void updateGain() {
  processor.setGain(fixedVolume ? 1.0f : dsp::volumeToGain(volume));
}

void flush() {
  buffer->clear();
  refill = true;
}

void initI2s(const settings::Settings& s) {
  i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
  chan.dma_desc_num = DMA_DESCRIPTORS;
  chan.dma_frame_num = FRAMES;
  chan.auto_clear = true;  // silence on underrun
  ESP_ERROR_CHECK(i2s_new_channel(&chan, &tx, nullptr));

  const auto width = s.bits == 16 ? I2S_DATA_BIT_WIDTH_16BIT : I2S_DATA_BIT_WIDTH_32BIT;
  i2s_std_config_t std_cfg = {};
  i2s_std_clk_config_t clk = I2S_STD_CLK_DEFAULT_CONFIG(44100);
  std_cfg.clk_cfg = clk;
  // The audio PLL gives an accurate, low-jitter 44.1 kHz family clock.
  std_cfg.clk_cfg.clk_src = I2S_CLK_SRC_APLL;
  i2s_std_slot_config_t philips =
      I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(width, I2S_SLOT_MODE_STEREO);
  i2s_std_slot_config_t msb =
      I2S_STD_MSB_SLOT_DEFAULT_CONFIG(width, I2S_SLOT_MODE_STEREO);
  std_cfg.slot_cfg = s.msbFormat ? msb : philips;
  std_cfg.gpio_cfg.mclk = s.mclk < 0 ? I2S_GPIO_UNUSED : static_cast<gpio_num_t>(s.mclk);
  std_cfg.gpio_cfg.bclk = static_cast<gpio_num_t>(s.bclk);
  std_cfg.gpio_cfg.ws = static_cast<gpio_num_t>(s.lrck);
  std_cfg.gpio_cfg.dout = static_cast<gpio_num_t>(s.dout);
  std_cfg.gpio_cfg.din = I2S_GPIO_UNUSED;
  ESP_ERROR_CHECK(i2s_channel_init_std_mode(tx, &std_cfg));
  ESP_ERROR_CHECK(i2s_channel_enable(tx));
  outBits = s.bits;
}

void outputTask(void*) {
  size_t lastTrack = 0;
  bool haveTrack = false;
  bool starved = true;
  int waited = 0;

  while (true) {
    if (paused || processor.silent()) {
      // Keep reading while a pause fades out, then stop.
      if (processor.silent() || starved) {
        vTaskDelay(pdMS_TO_TICKS(10));
        continue;
      }
    }

    if (refill) {
      // Build up a cushion after a start or seek; give up waiting for short tails.
      if (buffer->used() < PREFILL_BYTES && waited < 100) {
        waited++;
        starved = true;
        vTaskDelay(pdMS_TO_TICKS(10));
        continue;
      }
      refill = false;
      waited = 0;
    }

    size_t track = 0;
    size_t bytes = buffer->read(reinterpret_cast<uint8_t*>(input), sizeof(input), track);
    if (bytes == 0) {
      if (playlistEnd.exchange(false)) {
        if (handler) handler->notifyAudioEnded();
      } else if (!starved && !paused) {
        underruns++;
        refill = true;
      }
      starved = true;
      vTaskDelay(pdMS_TO_TICKS(10));
      continue;
    }
    starved = false;

    if (!haveTrack || track != lastTrack) {
      haveTrack = true;
      lastTrack = track;
      if (handler) handler->notifyAudioReachedPlayback();
    }

    const size_t frames = bytes / PcmBuffer::FRAME_BYTES;
    processor.process(input, output, frames, outBits);

    size_t written = 0;
    const size_t outBytes = frames * 2 * (outBits / 8);
    if (i2s_channel_write(tx, output, outBytes, &written, 1000) != ESP_OK) {
      ESP_LOGW(TAG, "I2S write failed");
    }
  }
}

}  // namespace

void init(const settings::Settings& s) {
  const size_t size = static_cast<size_t>(s.bufferKb) * 1024;
  auto* storage = static_cast<uint8_t*>(heap_caps_malloc(size, MALLOC_CAP_SPIRAM));
  ESP_ERROR_CHECK(storage ? ESP_OK : ESP_ERR_NO_MEM);
  buffer = new PcmBuffer(storage, size);
  initI2s(s);
  volume = static_cast<uint32_t>(s.startVolume * 65535 / 100);
  apply(s);
  BaseType_t created = xTaskCreatePinnedToCoreWithCaps(
      outputTask, "audio_out", 8192, nullptr, 18, nullptr, 1,
      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  ESP_ERROR_CHECK(created == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
}

void apply(const settings::Settings& s) {
  fixedVolume = s.fixedVolume;
  processor.setTrimDb(s.trimDb);
  processor.setChannels(static_cast<dsp::Channels>(s.channels));
  eq::Config config;
  if (eq::parse(s.eq, config)) eq::instance().setConfig(config);
  updateGain();
}

void attach(std::shared_ptr<cspot::SpircHandler> spirc) {
  handler = std::move(spirc);

  handler->getTrackPlayer()->setDataCallback(
      [](uint8_t* data, size_t bytes, std::string_view trackId) {
        return buffer->write(data, bytes, std::hash<std::string_view>()(trackId));
      });

  handler->setEventHandler([](std::unique_ptr<cspot::SpircHandler::Event> event) {
    using Type = cspot::SpircHandler::EventType;
    switch (event->eventType) {
      case Type::PLAY_PAUSE: {
        const bool pause = std::get<bool>(event->data);
        processor.setMuted(pause);
        paused = pause;
        break;
      }
      case Type::PLAYBACK_START:
        flush();
        playlistEnd = false;
        break;
      case Type::FLUSH:
      case Type::SEEK:
      case Type::DISC:
        flush();
        break;
      case Type::DEPLETED:
        playlistEnd = true;
        break;
      case Type::VOLUME:
        volume = static_cast<uint32_t>(std::get<int>(event->data));
        updateGain();
        break;
      case Type::TRACK_INFO: {
        const auto& info = std::get<cspot::TrackInfo>(event->data);
        std::lock_guard<std::mutex> lock(trackInfoMutex);
        trackTitle = info.name;
        trackArtist = info.artist;
        break;
      }
      default:
        break;
    }
  });
}

Status status() {
  Status st = {};
  st.playing = !paused;
  st.bufferPercent = buffer ? static_cast<unsigned>(100ULL * buffer->used() / buffer->capacity()) : 0;
  st.underruns = underruns;
  st.clipped = processor.clippedSamples();
  st.volumePercent = volume * 100 / 65535;
  {
    std::lock_guard<std::mutex> lock(trackInfoMutex);
    st.trackTitle = trackTitle;
    st.artist = trackArtist;
  }
  return st;
}

}  // namespace player
