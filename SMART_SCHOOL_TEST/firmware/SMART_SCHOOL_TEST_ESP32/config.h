#pragma once
#include <Arduino.h>

#if __has_include("secrets.h")
#include "secrets.h"
#endif

// Existing recorded wiring; LED colors are labels from the inventory, not physically verified.
#define I2C_SDA_PIN 21
#define I2C_SCL_PIN 22
#define I2C_CLOCK_HZ 100000UL
#define LCD_COLUMNS 16
#define LCD_ROWS 2
#define FINGER_RX_PIN 16
#define FINGER_TX_PIN 17
#define FINGER_UART_NUM 2
#define SUCCESS_LED_PIN 25
#define WARNING_LED_PIN 26
#define BUZZER_PIN 27
#define ENROLL_BUTTON_PIN 32
#define RESERVED_BUTTON_PIN 33

#define SMART_SCHOOL_TEST_BUILD 1
#define DEVICE_ID "SMART-SCHOOL-TEST-DEVICE-01"
#define CLASS_ID "TEST-CLASS-01"
#define TEST_STUDENT_A_ID "TEST-STUDENT-EXAMPLE-A"
#define TEST_STUDENT_B_ID "TEST-STUDENT-EXAMPLE-B"
#ifndef TEST_ENROLLMENT_ENABLED
#define TEST_ENROLLMENT_ENABLED 0
#endif
#ifndef BACKEND_MODE_MOCK
#define BACKEND_MODE_MOCK 0
#endif
#ifndef SMART_DEVICE_CONFIGURED
#define SMART_DEVICE_CONFIGURED 0
#endif
#ifndef SMART_SUPABASE_URL
#define SMART_SUPABASE_URL ""
#endif
#ifndef SMART_SUPABASE_PUBLISHABLE_KEY
#define SMART_SUPABASE_PUBLISHABLE_KEY ""
#endif
#ifndef SMART_DEVICE_EMAIL
#define SMART_DEVICE_EMAIL ""
#endif
#ifndef SMART_DEVICE_PASSWORD
#define SMART_DEVICE_PASSWORD ""
#endif
#ifndef SMART_SUPABASE_ROOT_CA
#define SMART_SUPABASE_ROOT_CA ""
#endif
#ifndef BUZZER_DRIVER_INSTALLED
#define BUZZER_DRIVER_INSTALLED 1
#endif

constexpr uint32_t SERIAL_BAUD=115200;
constexpr uint32_t FINGER_BAUD_PRIMARY=57600;
constexpr uint32_t FINGER_BAUD_FALLBACK=9600;
constexpr uint32_t BUTTON_DEBOUNCE_MS=35;
constexpr uint32_t FINGER_WAIT_MS=30000;
constexpr uint32_t FINGER_REMOVE_WAIT_MS=15000;
constexpr uint8_t I2C_LCD_CANDIDATES[]={0x27,0x3F};

// Test firmware is deliberately fail-closed. A future test project must use
// its own Supabase URL and configuration; production identifiers are rejected.
inline bool testBackendConfigurationSafe() {
  const String url = SMART_SUPABASE_URL;
  if (url.length() == 0) return false;
  if (url.indexOf("dnkaxkxncgnrgijrmstx") >= 0 ||
      url.indexOf("mounaelkhattar2-stack") >= 0 ||
      String(DEVICE_ID) == "ESP32-TCSF1-DEV-01" ||
      String(CLASS_ID) == "TCSF1") return false;
  return url.startsWith("https://") && url.endsWith(".supabase.co");
}
