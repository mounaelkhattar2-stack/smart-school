#include "rtc_manager.h"

static bool plausibleDateTime(const DateTime &dt) {
  if (!dt.isValid()) return false;
  if (dt.year() < 2024 || dt.year() > 2099) return false;
  return dt.month() >= 1 && dt.month() <= 12 &&
         dt.day() >= 1 && dt.day() <= 31 &&
         dt.hour() <= 23 && dt.minute() <= 59 && dt.second() <= 59;
}

bool RtcManager::begin() {
  detected_ = rtc_.begin();
  if (!detected_) {
    Serial.println("DS3231 not detected.");
    return false;
  }

  lostPower_ = rtc_.lostPower();
  const DateTime current = rtc_.now();
  valid_ = !lostPower_ && plausibleDateTime(current);
  Serial.printf("DS3231 detected; lostPower=%s; clock=%s\n",
                lostPower_ ? "YES" : "NO", valid_ ? "VALID" : "INVALID");
  if (!valid_) {
    Serial.println("RTC time is unavailable; no compile-time timestamp will be substituted. Set the RTC before recording attendance.");
  }
  return valid_;
}

DateTime RtcManager::now() const {
  return rtc_.now();
}

uint32_t RtcManager::dateKey() const {
  if (!ready()) return 0;
  const DateTime dt = rtc_.now();
  if (!plausibleDateTime(dt)) return 0;
  return (uint32_t)dt.year() * 10000UL + dt.month() * 100UL + dt.day();
}

void RtcManager::format(char *dateOut, size_t dateSize,
                        char *timeOut, size_t timeSize) const {
  if (dateOut && dateSize) snprintf(dateOut, dateSize, "RTC unavailable");
  if (timeOut && timeSize) snprintf(timeOut, timeSize, "--:--:--");
  if (!ready() || !dateOut || !dateSize || !timeOut || !timeSize) return;

  const DateTime dt = rtc_.now();
  if (!plausibleDateTime(dt)) return;
  snprintf(dateOut, dateSize, "%04d-%02d-%02d", dt.year(), dt.month(), dt.day());
  snprintf(timeOut, timeSize, "%02d:%02d:%02d", dt.hour(), dt.minute(), dt.second());
}

bool RtcManager::synchronizeFromTrustedLocalTime(const DateTime &serverLocalTime, bool authenticated) {
  if (!authenticated || !detected_ || !plausibleDateTime(serverLocalTime)) return false;
  rtc_.adjust(serverLocalTime);
  lostPower_ = false;
  valid_ = true;
  Serial.println("RTC synchronized from authenticated backend time.");
  return true;
}

bool RtcManager::synchronizeFromBuildTime() {
  if (!detected_) return false;
  // __DATE__/__TIME__ are supplied by the local Windows compiler. The operator
  // explicitly invokes SETCLOCK; startup never adjusts the RTC automatically.
  const DateTime buildLocalTime(F(__DATE__), F(__TIME__));
  if (!plausibleDateTime(buildLocalTime)) return false;
  rtc_.adjust(buildLocalTime);  // RTClib also clears DS3231's oscillator-stop flag.
  lostPower_ = false;
  valid_ = true;
  Serial.printf("Horloge reglee depuis l'heure locale du PC au build: %04u-%02u-%02u %02u:%02u:%02u\n",
                buildLocalTime.year(), buildLocalTime.month(), buildLocalTime.day(),
                buildLocalTime.hour(), buildLocalTime.minute(), buildLocalTime.second());
  return true;
}
