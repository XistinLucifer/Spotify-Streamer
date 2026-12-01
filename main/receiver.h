#pragma once
#include "settings.h"

// Spotify Connect: local discovery, sign-in and the session loop.
namespace receiver {
void start(const settings::Settings& s);
}
