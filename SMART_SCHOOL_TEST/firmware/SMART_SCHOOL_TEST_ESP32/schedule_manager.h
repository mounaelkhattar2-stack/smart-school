#pragma once
#include "models.h"
#include <RTClib.h>

class ScheduleManager {
 public:
  void begin();
  bool getCurrentOrNext(const DateTime &now, Lesson &lesson, uint8_t &index) const;
  uint32_t occurrenceKey(uint32_t dateKey, uint8_t index) const;
  const char *modeLabelFrench() const;
 private:
  ProviderMode mode_ = ProviderMode::UNAVAILABLE;
};
