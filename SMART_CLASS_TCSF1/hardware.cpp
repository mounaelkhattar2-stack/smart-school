#include "hardware.h"
#include "config.h"

void Hardware::DebouncedButton::begin(uint8_t gpio) {
  pin = gpio;
  pinMode(pin, INPUT_PULLUP);
  stable = lastRead = digitalRead(pin);
  changedAt = millis();
  pressedEvent = false;
}

void Hardware::DebouncedButton::update() {
  const bool reading = digitalRead(pin);
  if (reading != lastRead) {
    lastRead = reading;
    changedAt = millis();
  }
  if (reading != stable && millis() - changedAt >= BUTTON_DEBOUNCE_MS) {
    stable = reading;
    if (stable == LOW) pressedEvent = true;
  }
}

bool Hardware::DebouncedButton::takePress() {
  update();
  const bool result = pressedEvent;
  pressedEvent = false;
  return result;
}

void Hardware::begin() {
  pinMode(SUCCESS_LED_PIN, OUTPUT);
  pinMode(WARNING_LED_PIN, OUTPUT);
#if BUZZER_DRIVER_INSTALLED
  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, LOW);
#else
  pinMode(BUZZER_PIN, INPUT);
#endif
  enroll_.begin(ENROLL_BUTTON_PIN);
  reserved_.begin(RESERVED_BUTTON_PIN);
  setLeds(false, false);
  for (uint8_t i = 0; i < 2; ++i) {
    setLeds(true, true); delay(100);
    setLeds(false, false); delay(100);
  }
  buzzerPattern_ = BuzzerPattern::NONE;
  setBuzzer(false);
}

bool Hardware::patternStep(uint8_t step, bool &on, uint16_t &durationMs) const {
  static const bool successOn[] = {true, false, true, false};
  static const uint16_t successMs[] = {130, 240, 130, 1};
  static const bool duplicateOn[] = {true, false};
  static const uint16_t duplicateMs[] = {130, 1};
  static const bool pendingOn[] = {true, false, true, false, true, false};
  static const uint16_t pendingMs[] = {130, 190, 130, 190, 130, 1};
  static const bool unauthorizedOn[] = {true, false};
  static const uint16_t unauthorizedMs[] = {620, 1};
  static const bool previousAbsenceOn[] = {false, true, false, true, false};
  static const uint16_t previousAbsenceMs[] = {500, 320, 240, 320, 1};
  static const bool enrollmentOn[] = {true, false, true, false};
  static const uint16_t enrollmentMs[] = {80, 70, 160, 80};
  static const bool errorOn[] = {true, false, true, false, true, false};
  static const uint16_t errorMs[] = {520, 250, 520, 250, 520, 1};
  switch (buzzerPattern_) {
    case BuzzerPattern::SUCCESS:
      if (step >= 4) return false;
      on=successOn[step]; durationMs=successMs[step]; return true;
    case BuzzerPattern::DUPLICATE:
      if (step >= 2) return false;
      on=duplicateOn[step]; durationMs=duplicateMs[step]; return true;
    case BuzzerPattern::PENDING:
      if (step >= 6) return false;
      on=pendingOn[step]; durationMs=pendingMs[step]; return true;
    case BuzzerPattern::UNAUTHORIZED:
      if (step >= 2) return false;
      on=unauthorizedOn[step]; durationMs=unauthorizedMs[step]; return true;
    case BuzzerPattern::PREVIOUS_ABSENCE:
      if (step >= 5) return false;
      on=previousAbsenceOn[step]; durationMs=previousAbsenceMs[step]; return true;
    case BuzzerPattern::ENROLLMENT:
      if (step >= 4) return false;
      on=enrollmentOn[step]; durationMs=enrollmentMs[step]; return true;
    case BuzzerPattern::ERROR:
      if (step >= 6) return false;
      on=errorOn[step]; durationMs=errorMs[step]; return true;
    default: return false;
  }
}

void Hardware::setBuzzer(bool on) {
#if BUZZER_DRIVER_INSTALLED
  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, on ? HIGH : LOW);
#else
  (void)on;
  pinMode(BUZZER_PIN, INPUT);
#endif
}

void Hardware::startBuzzer(BuzzerPattern pattern) {
  queuedBuzzerPattern_=BuzzerPattern::NONE;
  buzzerPattern_=pattern; buzzerStep_=0; buzzerChangedAt_=millis();
  bool on=false; uint16_t duration=0;
  if (patternStep(0,on,duration)) setBuzzer(on);
  else { buzzerPattern_=BuzzerPattern::NONE; setBuzzer(false); }
}

void Hardware::updateBuzzer() {
  if (buzzerPattern_==BuzzerPattern::NONE || millis()-buzzerChangedAt_ < 1) return;
  bool on=false; uint16_t duration=0;
  patternStep(buzzerStep_,on,duration);
  if (millis()-buzzerChangedAt_ < duration) return;
  ++buzzerStep_; buzzerChangedAt_=millis();
  if (!patternStep(buzzerStep_,on,duration)) {
    buzzerPattern_=BuzzerPattern::NONE;
    if(queuedBuzzerPattern_!=BuzzerPattern::NONE){const BuzzerPattern next=queuedBuzzerPattern_;queuedBuzzerPattern_=BuzzerPattern::NONE;startBuzzer(next);return;}
    setBuzzer(false); return;
  }
  setBuzzer(on);
}

void Hardware::buzzerSuccess() { startBuzzer(BuzzerPattern::SUCCESS); }
void Hardware::buzzerDuplicate() { startBuzzer(BuzzerPattern::DUPLICATE); }
void Hardware::buzzerPending() { startBuzzer(BuzzerPattern::PENDING); }
void Hardware::buzzerUnauthorized() { startBuzzer(BuzzerPattern::UNAUTHORIZED); }
void Hardware::buzzerPreviousAbsence() {
  if(buzzerPattern_==BuzzerPattern::SUCCESS){queuedBuzzerPattern_=BuzzerPattern::PREVIOUS_ABSENCE;return;}
  startBuzzer(BuzzerPattern::PREVIOUS_ABSENCE);
}
void Hardware::buzzerEnrollmentSuccess() { startBuzzer(BuzzerPattern::ENROLLMENT); }
void Hardware::buzzerError() { startBuzzer(BuzzerPattern::ERROR); }

void Hardware::setLeds(bool green, bool red) {
  digitalWrite(SUCCESS_LED_PIN, green ? HIGH : LOW);
  digitalWrite(WARNING_LED_PIN, red ? HIGH : LOW);
}

bool Hardware::takeEnrollPress() { return enroll_.takePress(); }
bool Hardware::takeReservedPress() { return reserved_.takePress(); }
void Hardware::updateButtons() { enroll_.update(); reserved_.update(); }
bool Hardware::enrollButtonDown() const { return digitalRead(ENROLL_BUTTON_PIN) == LOW; }
bool Hardware::reservedButtonDown() const { return digitalRead(RESERVED_BUTTON_PIN) == LOW; }
