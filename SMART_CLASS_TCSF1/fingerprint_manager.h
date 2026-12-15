#pragma once
#include <Arduino.h>
#include <Adafruit_Fingerprint.h>
#include "config.h"
enum class FingerprintProgress : uint8_t { FIRST_CAPTURE, REMOVE_FOR_SECOND,
  SECOND_CAPTURE, TEMPLATE_SAVED, ERROR };
typedef void (*FingerprintProgressCallback)(FingerprintProgress, uint8_t);

class FingerprintManager {
 public:
  void begin();
  bool ready() const { return ready_; }
  uint8_t lastCode() const { return lastCode_; }
  uint16_t matchedId() const { return finger_.fingerID; }
  uint16_t confidence() const { return finger_.confidence; }
  uint16_t templateCount();
  uint8_t scan();
  uint8_t convertAndSearch();
  bool waitForImage(uint32_t timeoutMs);
  bool waitForRemoval(uint32_t timeoutMs);
  bool enrollStudent(uint8_t templateId, FingerprintProgressCallback callback);
  uint8_t deleteTemplate(uint8_t templateId);
 private:
  HardwareSerial serial_{FINGER_UART_NUM};
  Adafruit_Fingerprint finger_{&serial_};
  bool ready_ = false;
  uint32_t lastImageErrorAt_ = 0;
  uint32_t lastSearchErrorAt_ = 0;
  uint8_t lastCode_ = 0;
  bool connectAt(uint32_t baud);
  bool readTemplateIndexPage(uint8_t page, uint8_t bitmap[32]);
  bool templateSlotOccupied(uint16_t id, bool &occupied);
};
