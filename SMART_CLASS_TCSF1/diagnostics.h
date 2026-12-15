#pragma once
#include <Arduino.h>
class DisplayManager;
class FingerprintManager;
class RtcManager;
class AttendanceManager;
class Hardware;

class SerialCommandReader {
 public:
  bool readLine(char *out, size_t capacity);
 private:
  char buffer_[64] = {};
  size_t length_ = 0;
  bool overflow_ = false;
};

void printSystemStatus(const DisplayManager &, FingerprintManager &, const RtcManager &, const AttendanceManager &, const Hardware &);
