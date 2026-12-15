#pragma once
#include <Arduino.h>
#include <RTClib.h>

class RtcManager {
 public:
  bool begin();
  bool ready() const { return detected_ && valid_; }
  bool detected() const { return detected_; }
  bool valid() const { return valid_; }
  bool lostPower() const { return lostPower_; }
  DateTime now() const;
  uint32_t dateKey() const;
  void format(char *dateOut, size_t dateSize, char *timeOut, size_t timeSize) const;
  bool synchronizeFromTrustedLocalTime(const DateTime &serverLocalTime, bool authenticated);
  bool synchronizeFromBuildTime();
 private:
  mutable RTC_DS3231 rtc_;
  bool detected_ = false;
  bool valid_ = false;
  bool lostPower_ = false;
};
