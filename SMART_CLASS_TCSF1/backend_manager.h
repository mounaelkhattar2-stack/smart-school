#pragma once
#include "models.h"
#include "attendance_queue.h"
class RtcManager;

class BackendManager {
 public:
  void begin(bool networkAvailable);
  void synchronizeClock(RtcManager &clock);
  bool syncPending(AttendanceReply &reply, bool force = false);
  ProviderMode mode() const { return mode_; }
  const char *modeLabelFrench() const;
  uint8_t pendingCount() const { return queue_.size(); }
  uint8_t quarantinedCount() const { return queue_.quarantinedCount(); }
  bool recoverQuarantined(const char *eventId) { return queue_.recover(eventId); }
  bool selectMockEnrollment(const char *selector);
  EnrollmentRequest pendingEnrollment() const { return enrollment_; }
  void clearEnrollment() { enrollment_ = {false,0,nullptr,nullptr}; }
  bool resolveTemplate(uint16_t templateId, StudentRecord &out) const;
  AttendanceReply submitAttendance(const StudentRecord &student, uint32_t occurrenceKey,
                                   const char *eventId, uint32_t scannedAt);
 private:
  ProviderMode mode_ = ProviderMode::UNAVAILABLE;
  EnrollmentRequest enrollment_{false,0,nullptr,nullptr};
  char eventIds_[8][48] = {};
  char studentKeys_[8][32] = {};
  uint32_t occurrenceKeys_[8] = {};
  uint8_t eventCursor_ = 0;
  char accessToken_[4096] = {};
  uint32_t accessTokenExpiresAt_ = 0;
  uint32_t nextQueueSyncAt_ = 0;
  uint32_t nextClockSyncAt_ = 0;
  uint32_t retryDelayMs_ = 5000;
  char configurationVersion_[37] = {};
  bool configurationStale_ = false;
  AttendanceQueue queue_;
  bool authenticateDevice();
  int postAuthenticatedRpc(const char *body, String &response);
  bool loadConfigurationVersion();
  bool saveConfigurationVersion(const char *version);
};
