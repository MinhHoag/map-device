#pragma once

// Copy this file to secrets.h (git-ignored) and fill in your phone hotspot.
// Leave the SSID empty to run fully offline.
#define MAP_WIFI_SSID ""
#define MAP_WIFI_PASSWORD ""

// Base user endpoint; the firmware appends /tasks for task operations.
#define MAP_BACKEND_URL "https://YOUR_PROJECT.mockapi.io/user/YOUR_USER_ID"
