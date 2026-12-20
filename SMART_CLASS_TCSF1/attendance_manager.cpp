#include "attendance_manager.h"
#include "backend_manager.h"

AttendanceReply AttendanceManager::record(const StudentRecord &s, uint32_t occurrence,
                                          const char *event, uint32_t scannedAt) {
  if (!backend_) return {AttendanceResult::UNAVAILABLE, PreviousLessonStatus::UNKNOWN, "SERVEUR INDISPONIBLE"};
  return backend_->submitAttendance(s, occurrence, event, scannedAt);
}