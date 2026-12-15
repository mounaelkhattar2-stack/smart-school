#include "diagnostics.h"
#include "display_manager.h"
#include "fingerprint_manager.h"
#include "rtc_manager.h"
#include "attendance_manager.h"
#include "hardware.h"
#include "config.h"
#include <Esp.h>

bool SerialCommandReader::readLine(char *out, size_t capacity) {
  if (!out || capacity == 0) return false;
  while (Serial.available() > 0) {
    const char ch = (char)Serial.read();
    if (ch == '\r' || ch == '\n') {
      if (overflow_) { length_ = 0; overflow_ = false; continue; }
      if (length_ == 0) continue;
      const size_t count = length_ < capacity - 1 ? length_ : capacity - 1;
      memcpy(out, buffer_, count);
      out[count] = '\0';
      length_ = 0;
      return true;
    }
    if (length_ < sizeof(buffer_) - 1) buffer_[length_++] = ch;
    else overflow_ = true;
  }
  return false;
}

void printSystemStatus(const DisplayManager &display, FingerprintManager &finger, const RtcManager &rtc, const AttendanceManager &attendance, const Hardware &hardware) {
  char date[20], time[16]; rtc.format(date, sizeof(date), time, sizeof(time));
  Serial.println("\n=== SMART CLASS TCSF1 STATUS ===");
  Serial.printf("LCD: %s address=0x%02X\n", display.ready() ? "OK" : "NOT FOUND", display.address());
  Serial.printf("RTC: %s clock=%s lostPower=%s date=%s time=%s\n",
                rtc.detected() ? "DETECTED" : "NOT FOUND",
                rtc.valid() ? "VALID" : "INVALID",
                rtc.lostPower() ? "YES" : "NO", date, time);
  Serial.printf("AS608: %s templates=%u\n", finger.ready() ? "OK" : "NOT FOUND", finger.ready() ? finger.templateCount() : 0);
  Serial.printf("Attendance source: backend provider; buzzer driver=%u; enroll button=%s; reserved button=%s; free heap=%u\n", BUZZER_DRIVER_INSTALLED, hardware.enrollButtonDown() ? "DOWN" : "UP", hardware.reservedButtonDown() ? "DOWN" : "UP", ESP.getFreeHeap());
}
