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

#define DEVICE_ID "ESP32-TCSF1-DEV-01"
#define CLASS_ID "TCSF1"
#ifndef BACKEND_MODE_MOCK
#define BACKEND_MODE_MOCK 1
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
