#include "rtc_manager.h"
#include "config.h"
#include <Preferences.h>
#include <sys/time.h>
#include <esp_timer.h>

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
#if !BACKEND_MODE_MOCK
  Preferences metadata;
  if (metadata.begin("school_clock", true)) {
    utcStored_ = metadata.getBool("utc", false) && valid_;
    metadata.end();
  }
  if (utcStored_) {
    timeval tv{static_cast<time_t>(current.unixtime()), 0};
    settimeofday(&tv, nullptr); // TLS bootstrap from a previously server-set RTC.
  }
#endif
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
#if !BACKEND_MODE_MOCK
  Serial.println("Production clock uses authenticated server UTC; SETCLOCK disabled.");
  return false;
#else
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
#endif
}

uint32_t RtcManager::utcNow() const {
  if (utcStored_ && ready() && !rtc_.lostPower()) {
    const DateTime value = rtc_.now();
    if (plausibleDateTime(value)) return value.unixtime();
  }
  if (trustedEpoch_) return trustedEpoch_ + (esp_timer_get_time() - trustedAtMicros_) / 1000000LL;
  return 0; // A legacy local-time RTC and unauthenticated NTP are not scan time.
}

bool RtcManager::synchronizeUtc(uint32_t epoch) {
  if (epoch < 1704067200UL || epoch > 4102444799UL) return false;
  trustedEpoch_ = epoch; trustedAtMicros_ = esp_timer_get_time();
  timeval tv{static_cast<time_t>(epoch), 0}; settimeofday(&tv, nullptr);
  if (!detected_) return true; // Online clock still available for this boot.
  Preferences metadata;
  if (!metadata.begin("school_clock", false)) return true;
  // Do not leave a UTC marker on an interrupted conversion from local time.
  if (!utcStored_ && metadata.putBool("utc", false) != 1) { metadata.end(); return true; }
  rtc_.adjust(DateTime(epoch));
  valid_ = true; lostPower_ = false;
  utcStored_ = metadata.putBool("utc", true) == 1;
  metadata.end();
  return true;
}
