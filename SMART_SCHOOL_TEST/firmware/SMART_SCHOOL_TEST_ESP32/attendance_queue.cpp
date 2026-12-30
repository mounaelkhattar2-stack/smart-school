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
  if (!ready_ || !eventId) return -1;
  for (uint8_t i=0;i<CAPACITY;++i) if (state_.items[i].status != FREE && !strcmp(state_.items[i].eventId,eventId)) return i;
  return -1;
}

bool AttendanceQueue::begin() {
  if (ready_) return true;
  if (!preferences_.begin("attendance_q", false)) return false;
  memset(&state_,0,sizeof(state_)); state_.magic=MAGIC;
  for (auto &item : state_.items) item.status=FREE;
  const bool stored=preferences_.isKey("state");
  if (stored) {
    const size_t length=preferences_.getBytesLength("state");
    if (length != sizeof(state_)) {
      // Leave the original bytes untouched until an operator can migrate them.
      Serial.println("Queue format differs; original storage retained; attendance blocked.");
      legacyData_=true; preferences_.end(); return false;
    } else if (preferences_.getBytes("state",&state_,sizeof(state_)) != sizeof(state_) ||
               state_.magic != MAGIC || state_.count > CAPACITY || state_.checksum != checksum(state_)) {
      Serial.println("Queue damaged; original storage retained; attendance blocked.");
      legacyData_=true;
      preferences_.end(); return false;
    }
  }
  for (uint8_t i=0;i<CAPACITY;++i) {
    const auto &item=state_.items[i];
    if (item.status==FREE) continue;
    if ((item.status!=PENDING && item.status!=QUARANTINED) ||
        item.eventId[36]!='\0' || strlen(item.eventId)!=36 || item.templateId<1 || item.templateId>127 ||
        item.scannedAt<1704067200UL || item.configurationVersion[36]!='\0' || strlen(item.configurationVersion)!=36 ||
        !memchr(item.reason,'\0',sizeof(item.reason))) {
      Serial.println("Queue entry is malformed; original storage retained; attendance blocked.");
      legacyData_=true; preferences_.end(); return false;
    }
  }
  state_.count=0; for (const auto &item : state_.items) if (item.status!=FREE) ++state_.count;
  state_.checksum=checksum(state_);
  if(!stored && preferences_.putBytes("state",&state_,sizeof(state_))!=sizeof(state_)) {
    preferences_.end(); return false;
  }
  ready_=true; return true;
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
  const int existing=find(event);
  if(existing>=0) {
    const auto &item=state_.items[existing];
    return item.status==PENDING && item.templateId==id && item.scannedAt==scannedAt &&
           !strcmp(item.configurationVersion,version);
  }
  if(findArchive(event)>=0) return false;
  int slot=-1; for (uint8_t i=0;i<CAPACITY;++i) if (state_.items[i].status==FREE) {slot=i;break;}
  if (slot<0) return false;
  auto &item=state_.items[slot]; memset(&item,0,sizeof(item));
  memcpy(item.eventId,event,37); memcpy(item.configurationVersion,version,37); item.templateId=id; item.scannedAt=scannedAt; item.status=PENDING; ++state_.count;
  if (save()) return true; memset(&item,0,sizeof(item));item.status=FREE;--state_.count;return false;
}

bool AttendanceQueue::peek(PendingAttendanceEvent &out) const {
  if (!ready_) return false;
  const StoredEvent *oldest=nullptr;
  for(const auto &item:state_.items)
    if(item.status==PENDING && (!oldest || item.scannedAt<oldest->scannedAt)) oldest=&item;
  if(!oldest) return false;
  memset(&out,0,sizeof(out)); memcpy(out.eventId,oldest->eventId,37);
  memcpy(out.configurationVersion,oldest->configurationVersion,37);
  out.templateId=oldest->templateId; out.scannedAt=oldest->scannedAt; return true;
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
  state_.items[i].status=PENDING; state_.items[i].reason[0]='\0';
  return save();
}

uint32_t AttendanceQueue::archiveChecksum(const StoredEvent &event) {
  const uint8_t *bytes=reinterpret_cast<const uint8_t *>(&event);
  uint32_t value=2166136261UL;
  for(size_t i=0;i<sizeof(event);++i) value=(value^bytes[i])*16777619UL;
  return value;
}

bool AttendanceQueue::sameStoredEvent(const StoredEvent &a,const StoredEvent &b) {
  return !memcmp(a.eventId,b.eventId,sizeof(a.eventId)) &&
         !memcmp(a.configurationVersion,b.configurationVersion,sizeof(a.configurationVersion)) &&
         a.templateId==b.templateId && a.scannedAt==b.scannedAt && a.status==b.status &&
         !memcmp(a.reason,b.reason,sizeof(a.reason));
}

bool AttendanceQueue::archiveKey(uint8_t slot,char *key,size_t capacity) const {
  return slot<CAPACITY && key && capacity>=4 && snprintf(key,capacity,"a%02u",slot)==3;
}

bool AttendanceQueue::readArchive(uint8_t slot,StoredEvent &out) {
  char key[4]; ArchiveRecord record{};
  if(!archiveKey(slot,key,sizeof(key)) || !preferences_.isKey(key) ||
     preferences_.getBytesLength(key)!=sizeof(record) ||
     preferences_.getBytes(key,&record,sizeof(record))!=sizeof(record) ||
     record.checksum!=archiveChecksum(record.event) || record.event.status!=QUARANTINED ||
     record.event.eventId[36]!='\0' || strlen(record.event.eventId)!=36) return false;
  out=record.event; return true;
}

int AttendanceQueue::findArchive(const char *eventId) {
  if(!eventId || !ready_) return -1;
  StoredEvent item{};
  for(uint8_t i=0;i<CAPACITY;++i)
    if(readArchive(i,item) && !strcmp(item.eventId,eventId)) return i;
  return -1;
}

bool AttendanceQueue::quarantineId(uint8_t index,char *out,size_t capacity) const {
  if(!ready_ || !out || capacity<37) return false;
  for(const auto &item:state_.items) if(item.status==QUARANTINED && index--==0) {
    if(item.eventId[36]!='\0' || strlen(item.eventId)!=36) return false;
    memcpy(out,item.eventId,37); return true;
  }
  return false;
}

bool AttendanceQueue::archiveId(uint8_t index,char *out,size_t capacity) {
  if(!ready_ || !out || capacity<37) return false;
  StoredEvent item{};
  for(uint8_t i=0;i<CAPACITY;++i) if(readArchive(i,item) && index--==0) {
    memcpy(out,item.eventId,37); return true;
  }
  return false;
}

uint8_t AttendanceQueue::archivedCount() {
  if(!ready_) return 0;
  uint8_t count=0; StoredEvent item{};
  for(uint8_t i=0;i<CAPACITY;++i) if(readArchive(i,item)) ++count;
  return count;
}

bool AttendanceQueue::archive(const char *eventId) {
  const int active=find(eventId);
  if(!ready_ || active<0 || state_.items[active].status!=QUARANTINED) return false;
  const StoredEvent item=state_.items[active];
  int slot=findArchive(eventId);
  if(slot>=0) {
    StoredEvent existing{};
    if(!readArchive(slot,existing) || !sameStoredEvent(existing,item)) return false;
  } else {
    char key[4];
    for(uint8_t i=0;i<CAPACITY;++i) {
      archiveKey(i,key,sizeof(key));
      if(!preferences_.isKey(key)) { slot=i; break; }
    }
    if(slot<0) return false;
    archiveKey(slot,key,sizeof(key));
    ArchiveRecord record{}; record.event=item; record.checksum=archiveChecksum(record.event);
    if(preferences_.putBytes(key,&record,sizeof(record))!=sizeof(record)) return false;
    StoredEvent verified{};
    if(!readArchive(slot,verified) || !sameStoredEvent(verified,item)) return false;
  }
  // The archive is durable before the active slot is released.
  memset(&state_.items[active],0,sizeof(item)); state_.items[active].status=FREE;
  if(state_.count) --state_.count;
  return save();
}

bool AttendanceQueue::restoreArchived(const char *eventId) {
  const int slot=findArchive(eventId);
  StoredEvent item{};
  if(slot<0 || !readArchive(slot,item)) return false;
  const int existing=find(eventId);
  if(existing>=0) {
    const auto &active=state_.items[existing];
    if(active.templateId!=item.templateId || active.scannedAt!=item.scannedAt ||
       strcmp(active.configurationVersion,item.configurationVersion)) return false;
    if(active.status==QUARANTINED && !recover(eventId)) return false;
  } else {
    int freeSlot=-1;
    for(uint8_t i=0;i<CAPACITY;++i) if(state_.items[i].status==FREE) { freeSlot=i; break; }
    if(freeSlot<0) return false;
    state_.items[freeSlot]=item; state_.items[freeSlot].status=PENDING;
    state_.items[freeSlot].reason[0]='\0'; ++state_.count;
    if(!save()) return false;
  }
  char key[4]; archiveKey(slot,key,sizeof(key));
  return preferences_.remove(key);
}

bool AttendanceQueue::exportArchived(const char *eventId,Print &output) {
  const int slot=findArchive(eventId); StoredEvent item{};
  if(slot<0 || !readArchive(slot,item)) return false;
  output.printf("QUEUE_RECORD event=%s version=%.*s template=%u scanned_at=%lu reason=%.*s\n",
    item.eventId,36,item.configurationVersion,item.templateId,
    static_cast<unsigned long>(item.scannedAt),static_cast<int>(sizeof(item.reason)),item.reason);
  return true;
}

bool AttendanceQueue::releaseArchived(const char *eventId) {
  const int slot=findArchive(eventId);
  if(slot<0 || find(eventId)>=0) return false;
  char key[4]; archiveKey(slot,key,sizeof(key));
  return preferences_.remove(key);
}
