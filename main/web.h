#pragma once
#include "settings.h"

namespace web {
// Serves the configuration page on port 80. In portal mode (own access point) every
// unknown URL redirects to the page and the player is not running.
void start(const settings::Settings& current, bool portal);
// Time of the last request, in microseconds since boot.
int64_t lastRequestUs();
}  // namespace web
