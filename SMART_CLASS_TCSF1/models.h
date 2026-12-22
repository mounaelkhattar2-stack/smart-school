#pragma once
#include <Arduino.h>

enum class ProviderMode : uint8_t { UNAVAILABLE, MOCK, SUPABASE };
enum class AttendanceResult : uint8_t { CONFIRMED, DUPLICATE, PENDING, REVIEW_REQUIRED, REJECTED, UNAVAILABLE };
enum class PreviousLessonStatus : uint8_t { UNKNOWN, ABSENT, NO_ABSENCE };

struct StudentRecord { uint8_t templateId; const char *studentKey; const char *displayName; bool authorized; };
struct EnrollmentRequest { bool pending; uint8_t templateId; const char *studentKey; const char *displayName; };
struct Lesson { const char *subject; const char *room; uint16_t startMinute; uint16_t endMinute; };
struct AttendanceReply { AttendanceResult result; PreviousLessonStatus previousLesson; const char *message; bool accessReview = false; char studentFirstName[16] = {}; char messageKey[32] = {}; };
