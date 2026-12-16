#pragma once
#include <Arduino.h>

class SchoolNetworkManager {
 public:
  void begin();
  void update();
  bool configured() const { return configured_; }
  bool connected() const;
  const char *statusFrench() const;
 private:
  bool configured_ = false;
  bool connectionReported_ = false;
  uint32_t nextAttemptAt_ = 0;
};
