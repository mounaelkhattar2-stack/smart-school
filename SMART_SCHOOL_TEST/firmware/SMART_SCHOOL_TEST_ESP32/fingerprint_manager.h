#pragma once
#include <Arduino.h>
#include <Adafruit_Fingerprint.h>
#include "config.h"
enum class FingerprintProgress : uint8_t { CHECKING_SLOT, FIRST_CAPTURE,
  CHECKING_DUPLICATE, REMOVE_FOR_SECOND, SECOND_CAPTURE, SAVING_TEMPLATE,
  VERIFYING_TEMPLATE, TEMPLATE_SAVED, ERROR };
typedef void (*FingerprintProgressCallback)(FingerprintProgress, uint8_t);
// A same-finger match during enrollment is a question for the server: the next
// template of the same student is legitimate, a foreign or orphan match is not.
// MAX_TEMPLATES means the finger belongs to this student but the server refuses
// a further template; the out-params carry its authoritative count and limit.
enum class DuplicateVerdict : int8_t { NOT_AUTHORIZED = -1, AUTHORIZED = 0, MAX_TEMPLATES = 1 };
typedef DuplicateVerdict (*FingerprintDuplicateCheck)(uint8_t matchedTemplateId,
    uint8_t &templateCount, uint8_t &templateLimit);
// Called before the first write with the sensor occupancy bitmap. The verdict
// separates "the sensor and the server disagree" from "the server could not be
// read": a failed refresh must never be treated as an empty mapping list.
enum class SlotCheckVerdict : int8_t { OK = 1, MISMATCH = 0, UNAVAILABLE = -1 };
typedef SlotCheckVerdict (*FingerprintSlotCheck)(const uint8_t sensorBitmap[16]);
enum class FingerprintEnrollmentResult : uint8_t { SUCCESS, SENSOR_NOT_READY,
  SENSOR_AUTH_FAILED, INDEX_READ_FAILED, NO_FREE_SLOT, CAPTURE_TIMEOUT,
  SENSOR_COMMUNICATION_ERROR, INVALID_CAPTURE, FINGER_ALREADY_REGISTERED,
  FINGERPRINT_SEARCH_FAILED, SAME_FINGER_NOT_RECOGNIZED, FINGER_MISMATCH, STORE_FAILED,
  VERIFICATION_FAILED, SLOT_MAPPING_MISMATCH, SLOT_CHECK_UNAVAILABLE,
  MAX_TEMPLATES_REACHED };

class FingerprintManager {
 public:
  void begin();
  bool ready() const { return ready_; }
  uint8_t lastCode() const { return lastCode_; }
  uint16_t matchedId() const { return finger_.fingerID; }
  uint16_t confidence() const { return finger_.confidence; }
  uint16_t templateCount();
  void printInfo(Print &out);
  // Bit N in the returned 16-byte array indicates whether sensor slot N is occupied.
  bool readOccupiedSlotBitmap(uint8_t out[16]);
  bool listOccupiedSlots(Print &out, uint8_t first = 1, uint8_t last = 127);
  uint8_t scan();
  uint8_t convertAndSearch();
  bool waitForImage(uint32_t timeoutMs);
  bool waitForRemoval(uint32_t timeoutMs);
  FingerprintEnrollmentResult enrollFirstAvailable(uint8_t &templateId, uint8_t existingTemplateCount,
      FingerprintProgressCallback callback, FingerprintDuplicateCheck duplicateCheck = nullptr,
      FingerprintSlotCheck slotCheck = nullptr);
  bool lastEnrollmentSlotOccupied(uint8_t &occupiedSlot);
  // Set only when enrollFirstAvailable stopped on MAX_TEMPLATES_REACHED: the
  // occupied slot that already belongs to this student's finger.
  uint8_t maxTemplatesMatchedSlot() const { return maxTemplatesMatchedSlot_; }
  // Server numbers captured with the refusal. Zero means the server did not
  // supply them, so the caller must not invent a limit.
  uint8_t maxTemplatesCount() const { return maxTemplatesCount_; }
  uint8_t maxTemplatesLimit() const { return maxTemplatesLimit_; }
  bool enrollStudent(uint8_t templateId, FingerprintProgressCallback callback);
  uint8_t deleteTemplate(uint8_t templateId);
 private:
  HardwareSerial serial_{FINGER_UART_NUM};
  Adafruit_Fingerprint finger_{&serial_};
  bool ready_ = false;
  uint32_t lastImageErrorAt_ = 0;
  uint32_t lastSearchErrorAt_ = 0;
  uint8_t lastCode_ = 0;
  uint8_t chosenSlot_ = 0;
  uint8_t maxTemplatesMatchedSlot_ = 0;
  uint8_t maxTemplatesCount_ = 0;
  uint8_t maxTemplatesLimit_ = 0;
  bool connectAt(uint32_t baud);
  bool readTemplateIndexPage(uint8_t page, uint8_t bitmap[32]);
  bool templateSlotOccupied(uint16_t id, bool &occupied);
  FingerprintEnrollmentResult enrollAtSlot(uint8_t slot,
      uint8_t existingTemplateCount, FingerprintProgressCallback callback,
      FingerprintDuplicateCheck duplicateCheck);
};
