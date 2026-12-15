#include "attendance_manager.h"
#include "backend_manager.h"
AttendanceReply AttendanceManager::record(const StudentRecord &s,uint32_t occurrence,const char *event){if(!backend_)return {AttendanceResult::UNAVAILABLE,PreviousLessonStatus::UNKNOWN,"SERVEUR INDISPONIBLE"};return backend_->submitMockAttendance(s,occurrence,event);}
