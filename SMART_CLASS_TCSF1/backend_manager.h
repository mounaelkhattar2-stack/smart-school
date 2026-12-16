#pragma once
#include "models.h"

class BackendManager {
 public:
  void begin(bool networkAvailable);
  ProviderMode mode() const { return mode_; }
  const char *modeLabelFrench() const;
  bool selectMockEnrollment(const char *selector);
  EnrollmentRequest pendingEnrollment() const { return enrollment_; }
  void clearEnrollment() { enrollment_ = {false,0,nullptr,nullptr}; }
  bool resolveTemplate(uint16_t templateId, StudentRecord &out) const;
  AttendanceReply submitAttendance(const StudentRecord &student, uint32_t occurrenceKey, const char *eventId);
 private:
  ProviderMode mode_ = ProviderMode::UNAVAILABLE;
  EnrollmentRequest enrollment_{false,0,nullptr,nullptr};
  char eventIds_[8][48] = {};
  char studentKeys_[8][32] = {};
  uint32_t occurrenceKeys_[8] = {};
  uint8_t eventCursor_ = 0;
  char accessToken_[2048] = {};
  uint32_t accessTokenExpiresAt_ = 0;
  bool authenticateDevice();
  int postAuthenticatedRpc(const char *body, String &response);
};
