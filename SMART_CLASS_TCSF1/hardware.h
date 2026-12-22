#pragma once
#include <Arduino.h>

class Hardware {
 public:
  void begin();
  void setLeds(bool green, bool red);
  void buzzerSuccess();
  void buzzerDuplicate();
  void buzzerPending();
  void buzzerUnauthorized();
  void buzzerPreviousAbsence();
  void buzzerEnrollmentSuccess();
  void buzzerError();
  void updateBuzzer();
  void updateButtons();
  bool takeEnrollPress();
  bool takeReservedPress();
  bool reservedButtonDown() const;
  bool enrollButtonDown() const;
 private:
  struct DebouncedButton {
    uint8_t pin;
    bool stable;
    bool lastRead;
    uint32_t changedAt;
    bool pressedEvent;
    void begin(uint8_t gpio);
    void update();
    bool takePress();
  } enroll_, reserved_;
  enum class BuzzerPattern : uint8_t { NONE, SUCCESS, DUPLICATE, PENDING, UNAUTHORIZED, PREVIOUS_ABSENCE, ENROLLMENT, ERROR };
  BuzzerPattern buzzerPattern_ = BuzzerPattern::NONE;
  BuzzerPattern queuedBuzzerPattern_ = BuzzerPattern::NONE;
  uint8_t buzzerStep_ = 0;
  uint32_t buzzerChangedAt_ = 0;
  void startBuzzer(BuzzerPattern pattern);
  void setBuzzer(bool on);
  bool patternStep(uint8_t step, bool &on, uint16_t &durationMs) const;
};
