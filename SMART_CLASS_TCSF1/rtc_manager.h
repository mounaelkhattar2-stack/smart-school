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
  uint32_t utcNow() const;
  bool synchronizeUtc(uint32_t epoch);
 private:
  mutable RTC_DS3231 rtc_;
  bool detected_ = false;
  bool valid_ = false;
  bool lostPower_ = false;
  bool utcStored_ = false;
  uint32_t trustedEpoch_ = 0;
  int64_t trustedAtMicros_ = 0;
};
