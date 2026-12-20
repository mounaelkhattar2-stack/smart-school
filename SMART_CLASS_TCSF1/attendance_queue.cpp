#include "attendance_queue.h"
#include <stddef.h>
#include <string.h>

uint32_t AttendanceQueue::checksum(const PersistedState &state) {
  const uint8_t *bytes = reinterpret_cast<const uint8_t *>(&state);
  uint32_t value = 2166136261UL;
  for (size_t i = offsetof(PersistedState, count); i < sizeof(state); ++i) value = (value ^ bytes[i]) * 16777619UL;
  return value;
}

int AttendanceQueue::find(const char *eventId) const {
  if (!eventId) return -1;
  for (uint8_t i=0;i<CAPACITY;++i) if (state_.items[i].status != FREE && !strcmp(state_.items[i].eventId,eventId)) return i;
  return -1;
}

bool AttendanceQueue::begin() {
  if (ready_) return true;
  if (!preferences_.begin("attendance_q", false)) return false;
  memset(&state_,0,sizeof(state_)); state_.magic=MAGIC;
  for (auto &item : state_.items) item.status=FREE;
  if (preferences_.isKey("state")) {
    const size_t length=preferences_.getBytesLength("state");
    if (length != sizeof(state_)) {
      // Preserve the old queue exactly for operator recovery. It is never silently deleted.
      uint8_t *legacy=new uint8_t[length];
      if (legacy && preferences_.getBytes("state",legacy,length)==length) {
        preferences_.putBytes("legacy_state",legacy,length); legacyData_=true;
      }
      delete[] legacy; preferences_.remove("state");
    } else if (preferences_.getBytes("state",&state_,sizeof(state_)) != sizeof(state_) ||
               state_.magic != MAGIC || state_.count > CAPACITY || state_.checksum != checksum(state_)) {
      Serial.println("Queue damaged; storage preserved under legacy_state; attendance blocked.");
      preferences_.putBytes("legacy_state",&state_,sizeof(state_)); legacyData_=true;
      preferences_.end(); return false;
    }
  }
  for (uint8_t i=0;i<CAPACITY;++i) {
    const auto &item=state_.items[i];
    if (item.status==FREE) continue;
    if (item.eventId[36]!='\0' || strlen(item.eventId)!=36 || item.templateId<1 || item.templateId>127 ||
        item.scannedAt<1704067200UL || item.configurationVersion[36]!='\0' || strlen(item.configurationVersion)!=36) {
      Serial.println("Queue entry has no valid mapping version; preserving it as quarantined.");
      state_.items[i].status=QUARANTINED; snprintf(state_.items[i].reason,sizeof(state_.items[i].reason),"INVALID_QUEUE_ENTRY");
    }
  }
  state_.count=0; for (const auto &item : state_.items) if (item.status!=FREE) ++state_.count;
  state_.checksum=checksum(state_); preferences_.putBytes("state",&state_,sizeof(state_)); ready_=true; return true;
}

bool AttendanceQueue::save() {
  if (!ready_) return false;
  state_.checksum=checksum(state_);
  if (preferences_.putBytes("state",&state_,sizeof(state_))==sizeof(state_)) return true;
  ready_=false; return false;
}

uint8_t AttendanceQueue::size() const { uint8_t n=0; for (const auto &item:state_.items) if (item.status==PENDING) ++n; return n; }
uint8_t AttendanceQueue::quarantinedCount() const { uint8_t n=0; for (const auto &item:state_.items) if (item.status==QUARANTINED) ++n; return n; }

bool AttendanceQueue::enqueue(uint16_t id,const char *event,uint32_t scannedAt,const char *version) {
  if (!ready_ || !event || !version || strlen(event)!=36 || strlen(version)!=36 || id<1 || id>127 || scannedAt<1704067200UL) return false;
  const int existing=find(event); if (existing>=0) return state_.items[existing].status==PENDING;
  int slot=-1; for (uint8_t i=0;i<CAPACITY;++i) if (state_.items[i].status==FREE) {slot=i;break;}
  if (slot<0) return false;
  auto &item=state_.items[slot]; memset(&item,0,sizeof(item));
  memcpy(item.eventId,event,37); memcpy(item.configurationVersion,version,37); item.templateId=id; item.scannedAt=scannedAt; item.status=PENDING; ++state_.count;
  if (save()) return true; memset(&item,0,sizeof(item));item.status=FREE;--state_.count;return false;
}

bool AttendanceQueue::peek(PendingAttendanceEvent &out) const {
  if (!ready_) return false;
  for (const auto &item:state_.items) if (item.status==PENDING) { memset(&out,0,sizeof(out)); memcpy(out.eventId,item.eventId,37); memcpy(out.configurationVersion,item.configurationVersion,37); out.templateId=item.templateId; out.scannedAt=item.scannedAt; return true; }
  return false;
}

bool AttendanceQueue::acknowledge(const char *eventId) {
  const int i=find(eventId); if (!ready_ || i<0 || state_.items[i].status!=PENDING) return false;
  memset(&state_.items[i],0,sizeof(state_.items[i])); state_.items[i].status=FREE; if(state_.count) --state_.count; return save();
}

bool AttendanceQueue::quarantine(const char *eventId,const char *reason) {
  const int i=find(eventId); if (!ready_ || i<0 || state_.items[i].status!=PENDING) return false;
  state_.items[i].status=QUARANTINED; snprintf(state_.items[i].reason,sizeof(state_.items[i].reason),"%s",reason&&reason[0]?reason:"PERMANENT_REJECTION"); return save();
}

bool AttendanceQueue::recover(const char *eventId) {
  const int i=find(eventId); if (!ready_ || i<0 || state_.items[i].status!=QUARANTINED) return false;
  state_.items[i].status=PENDING; state_.items[i].reason[0]='\\0';
  return save();
}
