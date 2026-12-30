#pragma once
#include "models.h"
class BackendManager;

class AttendanceManager {
 public:
  void begin(BackendManager &backend) { backend_=&backend; }
  AttendanceReply record(const StudentRecord &student, uint32_t occurrenceKey,
                         const char *eventId, uint32_t scannedAt);
 private:
  BackendManager *backend_=nullptr;
};