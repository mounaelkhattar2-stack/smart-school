#pragma once
#include "models.h"
#include "attendance_queue.h"
class RtcManager;

enum class DeviceEnrollmentPhase : uint8_t { NONE, CLAIMED, SENSOR_ACTIVE, COMPLETE_PENDING, FAILURE_PENDING, REVIEW_REQUIRED, STORAGE_BLOCKED };
enum class EnrollmentSyncEvent : uint8_t { NONE, REQUEST_CLAIMED, ENROLLED, FAILED, REVIEW_REQUIRED, REVIEW_RESOLVED, MAX_TEMPLATES_REFUSED };
// CONFIRMED: the server still holds this claim; CLEARED: the claim is gone or
// blocked, so the local state was cleared and the sensor must stay untouched;
// RETRY_LATER: the server was unreachable, so nothing was changed.
// AT_TEMPLATE_LIMIT: the claim is valid but the student already holds the
// server-authorized maximum, so the sensor must not be opened at all.
enum class EnrollmentClaimCheck : uint8_t { CONFIRMED, CLEARED, RETRY_LATER, AT_TEMPLATE_LIMIT };
// A same-finger match is not automatically wrong: the 2nd..Nth template of the
// same student is legitimate. The server decides, and a student already at the
// pilot limit gets a distinct verdict so the terminal can refuse loudly instead
// of reporting a generic duplicate.
enum class EnrollmentDuplicateVerdict : uint8_t { NOT_AUTHORIZED, ALLOWED, MAX_TEMPLATES_REACHED };

struct DeviceEnrollmentState {
  DeviceEnrollmentPhase phase = DeviceEnrollmentPhase::NONE;
  char requestId[37] = {};
  uint8_t templateId = 0;
  char failureCode[32] = {};
};

// The server-refused cap as the terminal last saw it: count and limit straight
// from the server receipt, zero when the server did not send them.
struct EnrollmentMaxTemplatesNotice {
  uint8_t templateCount = 0;
  uint8_t templateLimit = 0;
  uint8_t matchedSlot = 0;
};

class BackendManager {
 public:
  void begin(bool networkAvailable);
  void synchronizeClock(RtcManager &clock);
  bool formatIdleScheduleLine(uint32_t utcEpoch, char *out, size_t capacity) const;
  bool syncPending(AttendanceReply &reply, bool force = false);
  ProviderMode mode() const { return mode_; }
  const char *modeLabelFrench() const;
  uint8_t pendingCount() const { return queue_.size(); }
  uint8_t quarantinedCount() const { return queue_.quarantinedCount(); }
  bool recoverQuarantined(const char *eventId) { return queue_.recover(eventId); }
  AttendanceQueue &attendanceQueue() { return queue_; }
  bool selectMockEnrollment(const char *selector);
  EnrollmentRequest pendingEnrollment() const { return enrollment_; }
  void clearEnrollment() { enrollment_ = {false,0,nullptr,nullptr}; }
  DeviceEnrollmentState deviceEnrollmentState() const { return enrollmentState_; }
  uint8_t enrollmentTemplateCount() const { return enrollmentTemplateCount_; }
  uint8_t enrollmentTemplateLimit() const { return enrollmentTemplateLimit_; }
  // Remembered server cap receipt so the main loop can show the exact numbers
  // after the failure report for MAX_TEMPLATES_REACHED is acknowledged.
  void setEnrollmentMaxTemplatesNotice(uint8_t templateCount, uint8_t templateLimit, uint8_t matchedSlot);
  EnrollmentMaxTemplatesNotice enrollmentMaxTemplatesNotice() const { return maxTemplatesNotice_; }
  bool refreshMappedTemplateSlots();
  bool isTemplateMapped(uint8_t templateId) const;
  // Compares the AS608 occupancy bitmap with the server's active mapping list.
  // Returns false when the server list could not be read, so an unreadable
  // server answer can never be mistaken for "no mappings".
  bool reconcileTemplateSlots(const uint8_t sensorBitmap[16], bool &mismatch) const;
  EnrollmentSyncEvent syncEnrollment(uint8_t &confirmedTemplateId);
  EnrollmentClaimCheck refreshEnrollmentClaim();
  // Asks the server whether a same-finger sensor match may become the student's
  // next template. On MAX_TEMPLATES_REACHED the out-params carry the server's
  // authoritative count and limit so the terminal can display them.
  EnrollmentDuplicateVerdict authorizeEnrollmentDuplicate(const char *requestId, uint8_t matchedTemplateId,
      uint8_t &templateCount, uint8_t &templateLimit);
  bool markEnrollmentSensorStarted(const char *requestId);
  // Used only when the sensor was NOT touched (the pre-write slot check could
  // not reach the server). Returns to CLAIMED so the next button press
  // re-confirms with the server instead of opening an uncertain review.
  bool abortEnrollmentSensorStart(const char *requestId);
  bool queueEnrollmentCompletion(const char *requestId, uint8_t templateId);
  bool queueEnrollmentFailure(const char *requestId, const char *failureCode);
  bool resolveTemplate(uint16_t templateId, StudentRecord &out) const;
  AttendanceReply submitAttendance(const StudentRecord &student, uint32_t occurrenceKey,
                                   const char *eventId, uint32_t scannedAt);
 private:
  ProviderMode mode_ = ProviderMode::UNAVAILABLE;
  EnrollmentRequest enrollment_{false,0,nullptr,nullptr};
  DeviceEnrollmentState enrollmentState_{};
  uint8_t enrollmentTemplateCount_ = 0;
  uint8_t enrollmentTemplateLimit_ = 5;
  EnrollmentMaxTemplatesNotice maxTemplatesNotice_{};
  uint8_t mappedTemplateSlots_[16] = {};
  bool mappedTemplateSlotsReady_ = false;
  bool enrollmentStorageReady_ = true;
  uint32_t nextEnrollmentSyncAt_ = 0;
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
  int postAuthenticatedFunction(const char *functionName, const char *body, String &response);
  bool loadConfigurationVersion();
  bool saveConfigurationVersion(const char *version);
  bool loadEnrollmentState();
  bool saveEnrollmentState(const DeviceEnrollmentState &state);
  bool clearEnrollmentState();
};
