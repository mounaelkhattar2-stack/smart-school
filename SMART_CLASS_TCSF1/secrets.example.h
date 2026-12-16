#pragma once
// Copy to secrets.h and fill locally. secrets.h is ignored by Git.
#define SMART_WIFI_SSID "YOUR_2_4_GHZ_WIFI_NAME"
#define SMART_WIFI_PASSWORD "YOUR_WIFI_PASSWORD"

// The device needs its own Supabase Auth account with no teacher/admin profile.
// Leave SMART_DEVICE_CONFIGURED at 0 until it is provisioned, the mapping is
// verified, and the project CA certificate is installed. Never commit secrets.h.
#define SMART_DEVICE_CONFIGURED 0
#define SMART_SUPABASE_URL "https://YOUR_PROJECT.supabase.co"
#define SMART_SUPABASE_PUBLISHABLE_KEY "YOUR_SUPABASE_PUBLISHABLE_KEY"
#define SMART_DEVICE_EMAIL "ESP32-TCSF1-DEV-01@devices.invalid"
#define SMART_DEVICE_PASSWORD "GENERATE_A_RANDOM_SECRET_OF_AT_LEAST_32_CHARACTERS"
#define SMART_SUPABASE_ROOT_CA "-----BEGIN CERTIFICATE-----\nREPLACE_WITH_VERIFIED_ROOT_CA\n-----END CERTIFICATE-----\n"
