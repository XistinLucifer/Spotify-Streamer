#pragma once
#include "settings.h"

namespace net {
// Joins the saved network. Returns false if it cannot be reached at boot.
bool connect(const settings::Settings& s);
// Opens the setup access point with a captive page. Never returns.
[[noreturn]] void runPortal(const settings::Settings& s);
// Restarts and opens the setup access point on the next boot.
[[noreturn]] void restartIntoPortal();
bool consumePortalRequest();
// Holding the button (active low) for 3 s and releasing it opens the portal.
void watchButton(int gpio);
}  // namespace net
