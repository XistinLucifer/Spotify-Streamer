#pragma once
#include <memory>
#include <string>

#include "settings.h"

namespace cspot {
class SpircHandler;
}

// The audio path: I2S output, PSRAM buffer, processing and cspot events.
namespace player {

// Sets up I2S and the buffer and starts the output task. Call once at boot.
void init(const settings::Settings& s);
// Connects a Spotify session to the output.
void attach(std::shared_ptr<cspot::SpircHandler> handler);
// Applies volume mode, trim, channel mode and EQ while playing.
void apply(const settings::Settings& s);

struct Status {
  bool playing;
  unsigned bufferPercent;
  unsigned underruns;
  unsigned clipped;
  unsigned volumePercent;
  std::string trackTitle;
  std::string artist;
};
Status status();

}  // namespace player
