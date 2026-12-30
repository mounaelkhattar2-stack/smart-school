#pragma once

#include <Arduino.h>
#include <LiquidCrystal_I2C.h>
#include "config.h"

enum LcdScreenState : uint8_t { LCD_STARTUP, LCD_IDLE, LCD_ENROLL_FIRST,
  LCD_ENROLL_REMOVE, LCD_ENROLL_SECOND, LCD_SUCCESS, LCD_REJECTED,
  LCD_DUPLICATE, LCD_ERROR, LCD_MESSAGE };

class DisplayManager {
 public:
  bool begin();
  bool ready() const { return ready_; }
  uint8_t address() const { return address_; }
  LcdScreenState state() const { return state_; }
  void displayClear();
  void displayShowRow(uint8_t row, const char *text);
  void displayShowMessage(const char *line1, const char *line2, LcdScreenState state = LCD_MESSAGE);
  void displayShowIdle(const char *clockRow, const char *lessonRow);
  void displayShowTime(const char *clockRow, const char *lessonRow);
  void displaySelfTest();
  void displaySetEnrollmentScreen(LcdScreenState state, const char *line1, const char *line2);
  void update();
  void scanBus();
 private:
  LiquidCrystal_I2C lcd27_{0x27, LCD_COLUMNS, LCD_ROWS};
  LiquidCrystal_I2C lcd3f_{0x3F, LCD_COLUMNS, LCD_ROWS};
  LiquidCrystal_I2C *lcd_ = nullptr;
  bool ready_ = false;
  bool wireStarted_ = false;
  uint8_t address_ = 0;
  LcdScreenState state_ = LCD_STARTUP;
  char text_[LCD_ROWS][96] = {};
  char rows_[LCD_ROWS][LCD_COLUMNS + 1] = {};
  uint8_t offsets_[LCD_ROWS] = {};
  uint32_t lastScrollAt_ = 0;
  void setText(uint8_t row, const char *text);
  void renderRow(uint8_t row, bool force = false);
};
