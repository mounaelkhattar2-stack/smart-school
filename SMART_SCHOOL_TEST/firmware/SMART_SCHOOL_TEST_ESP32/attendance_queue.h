#pragma once
#include <Arduino.h>
#include <Preferences.h>

struct PendingAttendanceEvent {
  char eventId[37];
  char configurationVersion[37];
  uint16_t templateId;
  uint32_t scannedAt;
};

class AttendanceQueue {
 public:
  static constexpr uint8_t CAPACITY = 32;
  bool begin();
  bool enqueue(uint16_t templateId, const char *eventId, uint32_t scannedAt, const char *configurationVersion);
  bool peek(PendingAttendanceEvent &out) const;
  bool acknowledge(const char *eventId);
  bool quarantine(const char *eventId, const char *reason);
  bool recover(const char *eventId);
  bool archive(const char *eventId);
  bool quarantineId(uint8_t index, char *out, size_t capacity) const;
  bool archiveId(uint8_t index, char *out, size_t capacity);
  uint8_t archivedCount();
  bool restoreArchived(const char *eventId);
  bool exportArchived(const char *eventId, Print &output);
  bool releaseArchived(const char *eventId);
  bool ready() const { return ready_; }
  uint8_t size() const;
  uint8_t quarantinedCount() const;
  bool hasLegacyData() const { return legacyData_; }
 private:
  static constexpr uint32_t MAGIC = 0x53535133UL;
  static constexpr uint8_t FREE = 0xFF;
  static constexpr uint8_t PENDING = 0;
  static constexpr uint8_t QUARANTINED = 1;
  struct StoredEvent {
    char eventId[37];
    char configurationVersion[37];
    uint16_t templateId;
    uint32_t scannedAt;
    uint8_t status;
    char reason[32];
  };
  struct PersistedState {
    uint32_t magic;
    uint32_t checksum;
    uint8_t count;
    StoredEvent items[CAPACITY];
  };
  Preferences preferences_;
  PersistedState state_{};
  bool ready_ = false;
  bool legacyData_ = false;
  bool save();
  static uint32_t checksum(const PersistedState &state);
  int find(const char *eventId) const;
  bool readArchive(uint8_t slot, StoredEvent &out);
  int findArchive(const char *eventId);
  bool archiveKey(uint8_t slot, char *key, size_t capacity) const;
  struct ArchiveRecord { StoredEvent event; uint32_t checksum; };
  static uint32_t archiveChecksum(const StoredEvent &event);
  static bool sameStoredEvent(const StoredEvent &a,const StoredEvent &b);
};
