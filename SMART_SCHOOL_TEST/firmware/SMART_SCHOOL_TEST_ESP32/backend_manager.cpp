#include "backend_manager.h"
#include "config.h"
#include "rtc_manager.h"
#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <cJSON.h>
#include <string.h>
#include <time.h>
#include <Preferences.h>
#include <stddef.h>

namespace {
constexpr uint32_t ENROLLMENT_RECORD_MAGIC = 0x53434531UL;
enum : uint8_t { STORED_ENROLLMENT_NONE=0, STORED_ENROLLMENT_CLAIMED=1,
                 STORED_ENROLLMENT_COMPLETE=2, STORED_ENROLLMENT_FAILURE=3,
                 STORED_ENROLLMENT_REVIEW=4, STORED_ENROLLMENT_SENSOR_ACTIVE=5 };
struct StoredEnrollmentRecord {
  uint32_t magic;
  uint8_t phase;
  uint8_t templateId;
  char requestId[37];
  char failureCode[32];
  uint32_t checksum;
};
uint32_t enrollmentRecordChecksum(const StoredEnrollmentRecord &record) {
  const uint8_t *bytes=reinterpret_cast<const uint8_t *>(&record);
  uint32_t value=2166136261UL;
  for(size_t i=0;i<offsetof(StoredEnrollmentRecord,checksum);++i) value=(value^bytes[i])*16777619UL;
  return value;
}
bool enrollmentUuid(const char *value) {
  if(!value||strlen(value)!=36)return false;
  for(size_t i=0;i<36;++i) {
    if(i==8||i==13||i==18||i==23) { if(value[i]!='-')return false; continue; }
    const char c=value[i];
    if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')||(c>='A'&&c<='F')))return false;
  }
  return true;
}
bool acceptedEnrollmentFailureCode(const char *value) {
  return value&&(!strcmp(value,"FINGERPRINT_EXISTS")||!strcmp(value,"INVALID_CAPTURE")||
    !strcmp(value,"INCOMPLETE_ENROLLMENT")||!strcmp(value,"SENSOR_COMMUNICATION")||
    !strcmp(value,"NO_SLOT_AVAILABLE")||!strcmp(value,"TEMPLATE_STATE_UNCERTAIN")||
    !strcmp(value,"SLOT_MAPPING_MISMATCH")||!strcmp(value,"MAX_TEMPLATES_REACHED"));
}
}

void BackendManager::begin(bool networkAvailable) {
  (void)networkAvailable;
#if BACKEND_MODE_MOCK
  mode_=ProviderMode::MOCK;
  Serial.println("BACKEND=MOCK: no school attendance transmitted or persisted.");
#elif SMART_DEVICE_CONFIGURED
  if(!testBackendConfigurationSafe()) {
    mode_=ProviderMode::UNAVAILABLE;
    Serial.println("TEST BACKEND CONFIGURATION REFUSED: missing or production endpoint detected; no network attendance enabled.");
    return;
  }
  if (!queue_.begin()) {
    Serial.println("Queue storage unavailable; attendance blocked, existing storage preserved.");
    mode_=ProviderMode::UNAVAILABLE; return;
  }
  mode_=ProviderMode::SUPABASE;
  loadConfigurationVersion();
  if(!loadEnrollmentState()) {
    enrollmentStorageReady_=false;
    enrollmentState_.phase=DeviceEnrollmentPhase::STORAGE_BLOCKED;
    Serial.println("Enrollment NVS state is invalid or unreadable; stored data preserved and enrollment blocked.");
  }
  Serial.printf("BACKEND=EDGE; server confirmation required; pending=%u quarantined=%u\n",queue_.size(),queue_.quarantinedCount());
#else
  mode_=ProviderMode::UNAVAILABLE;
  Serial.println("BACKEND=UNCONFIGURED: device identity and verified TLS CA required.");
#endif
}

const char *BackendManager::modeLabelFrench() const {
  if(mode_==ProviderMode::MOCK)return "MODE TEST HORS LIGNE";
  if(mode_==ProviderMode::SUPABASE)return "SUPABASE EDGE";
  return "SERVEUR INDISPONIBLE";
}

bool BackendManager::selectMockEnrollment(const char *s) {
  if(mode_!=ProviderMode::MOCK||!s)return false;
  if(!strcmp(s,"SAMPLE A"))enrollment_={true,101,"TEST-STUDENT-EXAMPLE-A","Sample A"};
  else if(!strcmp(s,"SAMPLE B"))enrollment_={true,111,"TEST-STUDENT-EXAMPLE-B","Sample B"};
  else return false;
  return true;
}

bool BackendManager::resolveTemplate(uint16_t id,StudentRecord &out) const {
#if BACKEND_MODE_MOCK
  if(id>=101&&id<=105){out={static_cast<uint8_t>(id),"TEST-STUDENT-EXAMPLE-A","Sample A",true};return true;}
  if(id>=111&&id<=115){out={static_cast<uint8_t>(id),"TEST-STUDENT-EXAMPLE-B","Sample B",true};return true;}
#else
  // Recognition is not identity authorization. Only the server mapping can
  // authorize a real student; no private student identifiers are inferred locally.
  if(id>=1&&id<=127){out={static_cast<uint8_t>(id),"SERVER-RESOLVED","",false};return true;}
#endif
  return false;
}

#if !BACKEND_MODE_MOCK && SMART_DEVICE_CONFIGURED
class BoundedResponse : public Stream {
 public:
  String text;
  bool overflow=false;
  size_t write(uint8_t byte) override { return write(&byte,1); }
  size_t write(const uint8_t *bytes,size_t length) override {
    if(text.length()+length>8192){overflow=true;return 0;}
    return text.concat(reinterpret_cast<const char *>(bytes),length)?length:0;
  }
  int available() override{return 0;}
  int read() override{return -1;}
  int peek() override{return -1;}
  void flush() override{}
};

static bool uuidPattern(const char *value) {
  if(!value || strlen(value)!=36) return false;
  for(size_t i=0;i<36;++i){ if(i==8||i==13||i==18||i==23){if(value[i]!='-')return false;continue;} const char c=value[i]; if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')||(c>='A'&&c<='F')))return false; }
  return true;
}

static const char *textField(const cJSON *json,const char *key) {
  const cJSON *field=cJSON_GetObjectItemCaseSensitive(json,key);
  return cJSON_IsString(field)&&field->valuestring?field->valuestring:"";
}
static bool readBoundedCountField(const cJSON *json,const char *key,uint8_t &value){
  const cJSON *field=cJSON_GetObjectItemCaseSensitive(json,key);
  if(!cJSON_IsNumber(field)||field->valuedouble<0||field->valuedouble>127)return false;
  const uint8_t parsed=static_cast<uint8_t>(field->valuedouble);
  if(field->valuedouble!=static_cast<double>(parsed))return false;
  value=parsed;
  return true;
}

static int postJson(const String &url,const char *authorization,const char *body,String &response) {
  if(!url.startsWith("https://")||!SMART_SUPABASE_ROOT_CA[0])return -1;
  WiFiClientSecure tls; tls.setCACert(SMART_SUPABASE_ROOT_CA);
  HTTPClient http; http.setConnectTimeout(5000); http.setTimeout(8000); http.setReuse(false);
  if(!http.begin(tls,url))return -1;
  http.addHeader("Content-Type","application/json");
  http.addHeader("apikey",SMART_SUPABASE_PUBLISHABLE_KEY);
  if(authorization&&authorization[0])http.addHeader("Authorization",authorization);
  int status=http.POST(String(body));
  BoundedResponse sink;
  if(status>0){
    if(http.getSize()>8192||http.writeToStream(&sink)<0||sink.overflow)status=-1;
    else response=sink.text;
  }
  http.end(); return status;
}
#endif

bool BackendManager::loadConfigurationVersion() {
  Preferences prefs; if(!prefs.begin("backend_cfg",true)) return false;
  const String value=prefs.getString("config_version",""); prefs.end();
  if(value.length()!=36) return false; snprintf(configurationVersion_,sizeof(configurationVersion_),"%s",value.c_str()); return true;
}

bool BackendManager::saveConfigurationVersion(const char *version) {
  if(!version || strlen(version)!=36) return false;
  Preferences prefs; if(!prefs.begin("backend_cfg",false)) return false;
  const bool ok=prefs.putString("config_version",version)==36; prefs.end();
  if(ok) snprintf(configurationVersion_,sizeof(configurationVersion_),"%s",version); return ok;
}

bool BackendManager::loadEnrollmentState() {
  enrollmentState_={};
  enrollmentState_.phase=DeviceEnrollmentPhase::NONE;
  Preferences prefs;
  // Open read-write so a first boot creates the empty namespace without
  // overwriting any existing state key; missing "state" simply means NONE.
  if(!prefs.begin("backend_enroll",false))return false;
  if(!prefs.isKey("state")) { prefs.end(); return true; }
  StoredEnrollmentRecord record{};
  const bool read=prefs.getBytesLength("state")==sizeof(record)&&
    prefs.getBytes("state",&record,sizeof(record))==sizeof(record);
  prefs.end();
  if(!read||record.magic!=ENROLLMENT_RECORD_MAGIC||record.checksum!=enrollmentRecordChecksum(record)||
     record.phase>STORED_ENROLLMENT_SENSOR_ACTIVE||record.requestId[36]!='\0'||record.failureCode[31]!='\0')return false;
  if(record.phase==STORED_ENROLLMENT_NONE) {
    if(record.templateId||record.requestId[0]||record.failureCode[0])return false;
    enrollmentState_={}; enrollmentState_.phase=DeviceEnrollmentPhase::NONE; return true;
  }
  if(!enrollmentUuid(record.requestId))return false;
  if(record.phase==STORED_ENROLLMENT_CLAIMED) {
    if(record.templateId||record.failureCode[0])return false;
    enrollmentState_.phase=DeviceEnrollmentPhase::CLAIMED;
  } else if(record.phase==STORED_ENROLLMENT_SENSOR_ACTIVE) {
    if(record.templateId||record.failureCode[0])return false;
    enrollmentState_.phase=DeviceEnrollmentPhase::SENSOR_ACTIVE;
  } else if(record.phase==STORED_ENROLLMENT_COMPLETE) {
    if(record.templateId<1||record.templateId>127||record.failureCode[0])return false;
    enrollmentState_.phase=DeviceEnrollmentPhase::COMPLETE_PENDING;
    enrollmentState_.templateId=record.templateId;
  } else if(record.phase==STORED_ENROLLMENT_FAILURE) {
    if(record.templateId||!acceptedEnrollmentFailureCode(record.failureCode))return false;
    enrollmentState_.phase=DeviceEnrollmentPhase::FAILURE_PENDING;
    snprintf(enrollmentState_.failureCode,sizeof(enrollmentState_.failureCode),"%s",record.failureCode);
  } else {
    if(record.templateId>127||record.failureCode[0])return false;
    enrollmentState_.phase=DeviceEnrollmentPhase::REVIEW_REQUIRED;
    enrollmentState_.templateId=record.templateId;
  }
  memcpy(enrollmentState_.requestId,record.requestId,sizeof(enrollmentState_.requestId));
  return true;
}

bool BackendManager::saveEnrollmentState(const DeviceEnrollmentState &state) {
  if(!enrollmentStorageReady_)return false;
  StoredEnrollmentRecord record{};
  record.magic=ENROLLMENT_RECORD_MAGIC;
  switch(state.phase) {
    case DeviceEnrollmentPhase::NONE: record.phase=STORED_ENROLLMENT_NONE; break;
    case DeviceEnrollmentPhase::CLAIMED: record.phase=STORED_ENROLLMENT_CLAIMED; break;
    case DeviceEnrollmentPhase::SENSOR_ACTIVE: record.phase=STORED_ENROLLMENT_SENSOR_ACTIVE; break;
    case DeviceEnrollmentPhase::COMPLETE_PENDING: record.phase=STORED_ENROLLMENT_COMPLETE; break;
    case DeviceEnrollmentPhase::FAILURE_PENDING: record.phase=STORED_ENROLLMENT_FAILURE; break;
    case DeviceEnrollmentPhase::REVIEW_REQUIRED: record.phase=STORED_ENROLLMENT_REVIEW; break;
    default:return false;
  }
  if(state.phase!=DeviceEnrollmentPhase::NONE) {
    if(!enrollmentUuid(state.requestId))return false;
    memcpy(record.requestId,state.requestId,sizeof(record.requestId));
  }
  if(state.phase==DeviceEnrollmentPhase::COMPLETE_PENDING) {
    if(state.templateId<1||state.templateId>127)return false;
    record.templateId=state.templateId;
  }
  if(state.phase==DeviceEnrollmentPhase::REVIEW_REQUIRED) {
    if(state.templateId>127)return false;
    record.templateId=state.templateId;
  }
  if(state.phase==DeviceEnrollmentPhase::FAILURE_PENDING) {
    if(!acceptedEnrollmentFailureCode(state.failureCode))return false;
    snprintf(record.failureCode,sizeof(record.failureCode),"%s",state.failureCode);
  }
  record.checksum=enrollmentRecordChecksum(record);
  Preferences prefs;
  if(!prefs.begin("backend_enroll",false))return false;
  const bool written=prefs.putBytes("state",&record,sizeof(record))==sizeof(record);
  StoredEnrollmentRecord verify{};
  const bool verified=written&&prefs.getBytesLength("state")==sizeof(verify)&&
    prefs.getBytes("state",&verify,sizeof(verify))==sizeof(verify)&&
    !memcmp(&record,&verify,sizeof(record));
  prefs.end();
  if(verified) { enrollmentState_=state; return true; }
  return false;
}

bool BackendManager::clearEnrollmentState() {
  DeviceEnrollmentState empty{}; empty.phase=DeviceEnrollmentPhase::NONE;
  return saveEnrollmentState(empty);
}

EnrollmentDuplicateVerdict BackendManager::authorizeEnrollmentDuplicate(const char *requestId,uint8_t matchedTemplateId,
    uint8_t &templateCount,uint8_t &templateLimit) {
  templateCount=0;
  templateLimit=0;
#if !BACKEND_MODE_MOCK && SMART_DEVICE_CONFIGURED
  if(mode_!=ProviderMode::SUPABASE||!WiFi.isConnected()||!requestId||
     !enrollmentUuid(requestId)||matchedTemplateId<1||matchedTemplateId>127)return EnrollmentDuplicateVerdict::NOT_AUTHORIZED;
  char body[192];
  snprintf(body,sizeof(body),"{"action":"check_duplicate","device_id":"%s","request_id":"%s","template_id":%u}",DEVICE_ID,requestId,matchedTemplateId);
  String response;
  if(postAuthenticatedFunction("fingerprint-enrollment",body,response)!=200)return EnrollmentDuplicateVerdict::NOT_AUTHORIZED;
  cJSON *json=cJSON_ParseWithOpts(response.c_str(),nullptr,true);
  if(!json)return EnrollmentDuplicateVerdict::NOT_AUTHORIZED;
  const char *result=textField(json,"result");
  const cJSON *templateField=cJSON_GetObjectItemCaseSensitive(json,"template_id");
  const bool sameRequest=!strcmp(textField(json,"request_id"),requestId);
  const bool sameTemplate=cJSON_IsNumber(templateField)&&
    templateField->valuedouble==static_cast<double>(matchedTemplateId);
  uint8_t count=0,limit=0;
  const bool validCounts=readBoundedCountField(json,"template_count",count)&&
    readBoundedCountField(json,"max_templates",limit);
  EnrollmentDuplicateVerdict verdict=EnrollmentDuplicateVerdict::NOT_AUTHORIZED;
  if(!strcmp(result,"ALLOW_DUPLICATE")&&sameRequest&&sameTemplate&&validCounts&&
     limit>=1&&limit<=5&&count>=1&&count<limit){
    templateCount=count;templateLimit=limit;
    verdict=EnrollmentDuplicateVerdict::ALLOWED;
  }else if(!strcmp(result,"MAX_TEMPLATES_REACHED")&&sameRequest&&sameTemplate&&validCounts&&
     limit>=1&&limit<=5&&count>=limit){
    // The student's finger matched, so this is the same person at the cap, not
    // a foreign template. Carry the server numbers through for the display.
    templateCount=count;templateLimit=limit;
    verdict=EnrollmentDuplicateVerdict::MAX_TEMPLATES_REACHED;
  }
  cJSON_Delete(json);
  return verdict;
#else
  (void)requestId;(void)matchedTemplateId;(void)templateCount;(void)templateLimit;
  return EnrollmentDuplicateVerdict::NOT_AUTHORIZED;
#endif
}

bool BackendManager::refreshMappedTemplateSlots() {
  mappedTemplateSlotsReady_=false;
#if !BACKEND_MODE_MOCK && SMART_DEVICE_CONFIGURED
  if(mode_!=ProviderMode::SUPABASE||!WiFi.isConnected())return false;
  char body[128];
  const int bodySize=snprintf(body,sizeof(body),
    "{"action":"list_mappings","device_id":"%s"}",DEVICE_ID);
  if(bodySize<0||bodySize>=static_cast<int>(sizeof(body)))return false;
  String response;
  if(postAuthenticatedFunction("fingerprint-enrollment",body,response)!=200)return false;
  cJSON *json=cJSON_ParseWithOpts(response.c_str(),nullptr,true);
  if(!json)return false;
  const cJSON *ids=cJSON_GetObjectItemCaseSensitive(json,"template_ids");
  bool valid=!strcmp(textField(json,"result"),"OK")&&cJSON_IsArray(ids)&&cJSON_GetArraySize(ids)<=127;
  uint8_t slots[16]={};
  if(valid) {
    const cJSON *item=nullptr;
    cJSON_ArrayForEach(item,ids) {
      if(!cJSON_IsNumber(item)||item->valuedouble<1||item->valuedouble>127||
         item->valuedouble!=static_cast<double>(static_cast<uint8_t>(item->valuedouble))) {
        valid=false;
        break;
      }
      const uint8_t templateId=static_cast<uint8_t>(item->valuedouble);
      const uint8_t mask=static_cast<uint8_t>(1U<<(templateId%8));
      if(slots[templateId/8]&mask) {
        valid=false;
        break;
      }
      slots[templateId/8]|=mask;
    }
  }
  cJSON_Delete(json);
  if(!valid)return false;
  memcpy(mappedTemplateSlots_,slots,sizeof(mappedTemplateSlots_));
  mappedTemplateSlotsReady_=true;
  return true;
#else
  return false;
#endif
}

bool BackendManager::isTemplateMapped(uint8_t templateId) const {
  if(!mappedTemplateSlotsReady_||templateId<1||templateId>127)return false;
  return (mappedTemplateSlots_[templateId/8]&(1U<<(templateId%8)))!=0;
}

bool BackendManager::reconcileTemplateSlots(const uint8_t sensorBitmap[16],bool &mismatch) const {
  mismatch=false;
  // No server answer means "unknown", never "empty". Returning false keeps the
  // caller from acting on a sensor picture the server cannot confirm.
  if(!sensorBitmap||!mappedTemplateSlotsReady_)return false;
  for(uint8_t slot=1;slot<=127;++slot){
    const bool sensorOccupied=(sensorBitmap[slot/8]&(1U<<(slot%8)))!=0;
    const bool serverMapped=isTemplateMapped(slot);
    if(sensorOccupied!=serverMapped){mismatch=true;return true;}
  }
  return true;
}

EnrollmentClaimCheck BackendManager::refreshEnrollmentClaim() {
#if !BACKEND_MODE_MOCK && SMART_DEVICE_CONFIGURED
  if(mode_!=ProviderMode::SUPABASE||!WiFi.isConnected()||!enrollmentStorageReady_||
     enrollmentState_.phase!=DeviceEnrollmentPhase::CLAIMED||
     !enrollmentUuid(enrollmentState_.requestId))return EnrollmentClaimCheck::RETRY_LATER;
  char body[128];
  snprintf(body,sizeof(body),"{"action":"claim","device_id":"%s"}",DEVICE_ID);
  String response;
  if(postAuthenticatedFunction("fingerprint-enrollment",body,response)!=200)return EnrollmentClaimCheck::RETRY_LATER;
  cJSON *json=cJSON_ParseWithOpts(response.c_str(),nullptr,true);
  if(!json)return EnrollmentClaimCheck::RETRY_LATER;
  const char *result=textField(json,"result");
  const char *requestId=textField(json,"request_id");
  const bool sameClaim=!strcmp(result,"PENDING")&&!strcmp(requestId,enrollmentState_.requestId);
  uint8_t templateCount=0,maxTemplates=0;
  // The server owns the per-student template limit. Accept any plausible value
  // instead of assuming five, so a pilot limit change cannot be misread as a
  // malformed receipt.
  const bool validCounts=readBoundedCountField(json,"template_count",templateCount)&&
    readBoundedCountField(json,"max_templates",maxTemplates)&&
    maxTemplates>=1&&maxTemplates<=5&&templateCount<=127;
  if(sameClaim&&validCounts){enrollmentTemplateCount_=templateCount;enrollmentTemplateLimit_=maxTemplates;}
  const bool blocked=!strcmp(result,"REVIEW_REQUIRED")||!strcmp(result,"NONE")||
    (!strcmp(result,"PENDING")&&!sameClaim);
  cJSON_Delete(json);
  if(sameClaim){
    if(!validCounts)return EnrollmentClaimCheck::RETRY_LATER;
    if(templateCount<maxTemplates)return EnrollmentClaimCheck::CONFIRMED;
    // The student already holds the server-authorized maximum. Keep the claim so
    // the caller can report the refusal explicitly; clearing it here would leave
    // the request stuck at CLAIMED with no record of why nothing happened.
    return EnrollmentClaimCheck::AT_TEMPLATE_LIMIT;
  }
  // A lost, expired, replaced or review-blocked claim must never reach the
  // sensor: the capture would store a template the server cannot map.
  if(blocked){clearEnrollmentState();return EnrollmentClaimCheck::CLEARED;}
  return EnrollmentClaimCheck::RETRY_LATER;
#else
  return EnrollmentClaimCheck::RETRY_LATER;
#endif
}

bool BackendManager::markEnrollmentSensorStarted(const char *requestId) {
  if(!enrollmentStorageReady_||enrollmentState_.phase!=DeviceEnrollmentPhase::CLAIMED||
     !requestId||strcmp(enrollmentState_.requestId,requestId))return false;
  DeviceEnrollmentState next=enrollmentState_;
  next.phase=DeviceEnrollmentPhase::SENSOR_ACTIVE;
  return saveEnrollmentState(next);
}

bool BackendManager::abortEnrollmentSensorStart(const char *requestId) {
  if(!enrollmentStorageReady_||enrollmentState_.phase!=DeviceEnrollmentPhase::SENSOR_ACTIVE||
     !requestId||strcmp(enrollmentState_.requestId,requestId))return false;
  DeviceEnrollmentState next=enrollmentState_;
  next.phase=DeviceEnrollmentPhase::CLAIMED;
  next.templateId=0;
  next.failureCode[0]='\0';
  return saveEnrollmentState(next);
}

bool BackendManager::queueEnrollmentCompletion(const char *requestId,uint8_t templateId) {
  if(!enrollmentStorageReady_||enrollmentState_.phase!=DeviceEnrollmentPhase::SENSOR_ACTIVE||
     !requestId||strcmp(enrollmentState_.requestId,requestId)||templateId<1||templateId>127)return false;
  DeviceEnrollmentState next=enrollmentState_;
  next.phase=DeviceEnrollmentPhase::COMPLETE_PENDING;
  next.templateId=templateId;
  next.failureCode[0]='\0';
  return saveEnrollmentState(next);
}

bool BackendManager::queueEnrollmentFailure(const char *requestId,const char *failureCode) {
  if(!enrollmentStorageReady_||(enrollmentState_.phase!=DeviceEnrollmentPhase::CLAIMED&&enrollmentState_.phase!=DeviceEnrollmentPhase::SENSOR_ACTIVE)||
     !requestId||strcmp(enrollmentState_.requestId,requestId)||!acceptedEnrollmentFailureCode(failureCode))return false;
  DeviceEnrollmentState next=enrollmentState_;
  next.phase=DeviceEnrollmentPhase::FAILURE_PENDING;
  next.templateId=0;
  snprintf(next.failureCode,sizeof(next.failureCode),"%s",failureCode);
  return saveEnrollmentState(next);
}

void BackendManager::setEnrollmentMaxTemplatesNotice(uint8_t templateCount,uint8_t templateLimit,uint8_t matchedSlot) {
  maxTemplatesNotice_.templateCount=templateCount;
  maxTemplatesNotice_.templateLimit=templateLimit;
  maxTemplatesNotice_.matchedSlot=matchedSlot;
}

EnrollmentSyncEvent BackendManager::syncEnrollment(uint8_t &confirmedTemplateId) {
  confirmedTemplateId=0;
#if !BACKEND_MODE_MOCK && SMART_DEVICE_CONFIGURED
  if(mode_!=ProviderMode::SUPABASE||!WiFi.isConnected()||!enrollmentStorageReady_||
     static_cast<int32_t>(millis()-nextEnrollmentSyncAt_)<0)return EnrollmentSyncEvent::NONE;
  nextEnrollmentSyncAt_=millis()+6500UL;
  char body[256];
  if(enrollmentState_.phase==DeviceEnrollmentPhase::NONE) {
    snprintf(body,sizeof(body),"{"action":"claim","device_id":"%s"}",DEVICE_ID);
    String response;
    if(postAuthenticatedFunction("fingerprint-enrollment",body,response)!=200)return EnrollmentSyncEvent::NONE;
    cJSON *json=cJSON_ParseWithOpts(response.c_str(),nullptr,true); if(!json)return EnrollmentSyncEvent::NONE;
    const char *result=textField(json,"result");
    if(!strcmp(result,"NONE")) { cJSON_Delete(json); return EnrollmentSyncEvent::NONE; }
    if(!strcmp(result,"REVIEW_REQUIRED")) { cJSON_Delete(json); return EnrollmentSyncEvent::REVIEW_REQUIRED; }
    const char *requestId=textField(json,"request_id");
    uint8_t templateCount=0,maxTemplates=0;
    const bool validCounts=readBoundedCountField(json,"template_count",templateCount)&&
      readBoundedCountField(json,"max_templates",maxTemplates)&&
      maxTemplates>=1&&maxTemplates<=5&&templateCount<=127;
    if(strcmp(result,"PENDING")||!enrollmentUuid(requestId)||!validCounts) { cJSON_Delete(json); return EnrollmentSyncEvent::NONE; }
    enrollmentTemplateCount_=templateCount;
    enrollmentTemplateLimit_=maxTemplates;
    if(templateCount>=maxTemplates) {
      DeviceEnrollmentState refusal{}; refusal.phase=DeviceEnrollmentPhase::FAILURE_PENDING;
      snprintf(refusal.requestId,sizeof(refusal.requestId),"%s",requestId);
      snprintf(refusal.failureCode,sizeof(refusal.failureCode),"%s","MAX_TEMPLATES_REACHED");
      const bool saved=saveEnrollmentState(refusal); cJSON_Delete(json);
      if(!saved)return EnrollmentSyncEvent::NONE;
      setEnrollmentMaxTemplatesNotice(templateCount,maxTemplates,0);
      return EnrollmentSyncEvent::MAX_TEMPLATES_REFUSED;
    }
    DeviceEnrollmentState claimed{}; claimed.phase=DeviceEnrollmentPhase::CLAIMED;
    snprintf(claimed.requestId,sizeof(claimed.requestId),"%s",requestId);
    const bool saved=saveEnrollmentState(claimed); cJSON_Delete(json);
    if(!saved)return EnrollmentSyncEvent::NONE;
    return EnrollmentSyncEvent::REQUEST_CLAIMED;
  }
  // REVIEW_REQUIRED blocks new work from the server side already; probing the
  // claim is how a terminal learns that Direction resolved the review.
  if(enrollmentState_.phase==DeviceEnrollmentPhase::REVIEW_REQUIRED) {
    snprintf(body,sizeof(body),"{"action":"claim","device_id":"%s"}",DEVICE_ID);
    String response;
    if(postAuthenticatedFunction("fingerprint-enrollment",body,response)!=200)return EnrollmentSyncEvent::NONE;
    cJSON *json=cJSON_ParseWithOpts(response.c_str(),nullptr,true); if(!json)return EnrollmentSyncEvent::NONE;
    const char *result=textField(json,"result");
    const char *requestId=textField(json,"request_id");
    if(!strcmp(result,"REVIEW_REQUIRED")) { cJSON_Delete(json); return EnrollmentSyncEvent::NONE; }
    if(!strcmp(result,"NONE")) {
      cJSON_Delete(json);
      return clearEnrollmentState()?EnrollmentSyncEvent::REVIEW_RESOLVED:EnrollmentSyncEvent::NONE;
    }
    uint8_t templateCount=0,maxTemplates=0;
    const bool validCounts=readBoundedCountField(json,"template_count",templateCount)&&
      readBoundedCountField(json,"max_templates",maxTemplates)&&
      maxTemplates>=1&&maxTemplates<=5&&templateCount<=127;
    if(strcmp(result,"PENDING")||!enrollmentUuid(requestId)||!validCounts) { cJSON_Delete(json); return EnrollmentSyncEvent::NONE; }
    enrollmentTemplateCount_=templateCount;
    enrollmentTemplateLimit_=maxTemplates;
    if(templateCount>=maxTemplates) {
      DeviceEnrollmentState refusal{}; refusal.phase=DeviceEnrollmentPhase::FAILURE_PENDING;
      snprintf(refusal.requestId,sizeof(refusal.requestId),"%s",requestId);
      snprintf(refusal.failureCode,sizeof(refusal.failureCode),"%s","MAX_TEMPLATES_REACHED");
      const bool saved=saveEnrollmentState(refusal); cJSON_Delete(json);
      if(!saved)return EnrollmentSyncEvent::NONE;
      setEnrollmentMaxTemplatesNotice(templateCount,maxTemplates,0);
      return EnrollmentSyncEvent::MAX_TEMPLATES_REFUSED;
    }
    DeviceEnrollmentState claimed{}; claimed.phase=DeviceEnrollmentPhase::CLAIMED;
    snprintf(claimed.requestId,sizeof(claimed.requestId),"%s",requestId);
    const bool saved=saveEnrollmentState(claimed); cJSON_Delete(json);
    return saved?EnrollmentSyncEvent::REQUEST_CLAIMED:EnrollmentSyncEvent::NONE;
  }
  if(enrollmentState_.phase==DeviceEnrollmentPhase::CLAIMED||
     enrollmentState_.phase==DeviceEnrollmentPhase::STORAGE_BLOCKED)return EnrollmentSyncEvent::NONE;
  if(enrollmentState_.phase==DeviceEnrollmentPhase::SENSOR_ACTIVE) {
    DeviceEnrollmentState uncertain=enrollmentState_;
    uncertain.phase=DeviceEnrollmentPhase::FAILURE_PENDING;
    uncertain.failureCode[0]='\0';
    snprintf(uncertain.failureCode,sizeof(uncertain.failureCode),"%s","TEMPLATE_STATE_UNCERTAIN");
    return saveEnrollmentState(uncertain)?EnrollmentSyncEvent::REVIEW_REQUIRED:EnrollmentSyncEvent::NONE;
  }
  if(enrollmentState_.phase==DeviceEnrollmentPhase::COMPLETE_PENDING) {
    snprintf(body,sizeof(body),"{"action":"complete","device_id":"%s","request_id":"%s","template_id":%u}",
      DEVICE_ID,enrollmentState_.requestId,enrollmentState_.templateId);
    String response;
    const int status=postAuthenticatedFunction("fingerprint-enrollment",body,response);
    if(status==409) {
      DeviceEnrollmentState review=enrollmentState_;
      review.phase=DeviceEnrollmentPhase::REVIEW_REQUIRED;
      if(saveEnrollmentState(review))return EnrollmentSyncEvent::REVIEW_REQUIRED;
      return EnrollmentSyncEvent::NONE;
    }
    if(status!=200)return EnrollmentSyncEvent::NONE;
    cJSON *json=cJSON_ParseWithOpts(response.c_str(),nullptr,true); if(!json)return EnrollmentSyncEvent::NONE;
    const cJSON *templateField=cJSON_GetObjectItemCaseSensitive(json,"template_id");
    const bool confirmed=!strcmp(textField(json,"result"),"ENROLLED")&&
      !strcmp(textField(json,"request_id"),enrollmentState_.requestId)&&cJSON_IsNumber(templateField)&&
      templateField->valuedouble==enrollmentState_.templateId;
    if(confirmed) {
      const uint8_t id=enrollmentState_.templateId;
      const bool cleared=clearEnrollmentState();
      cJSON_Delete(json);
      if(cleared) { confirmedTemplateId=id; return EnrollmentSyncEvent::ENROLLED; }
      return EnrollmentSyncEvent::NONE;
    }
    cJSON_Delete(json); return EnrollmentSyncEvent::NONE;
  }
  if(enrollmentState_.phase==DeviceEnrollmentPhase::FAILURE_PENDING) {
    snprintf(body,sizeof(body),"{"action":"fail","device_id":"%s","request_id":"%s","failure_code":"%s"}",
      DEVICE_ID,enrollmentState_.requestId,enrollmentState_.failureCode);
    String response; const int status=postAuthenticatedFunction("fingerprint-enrollment",body,response);
    if(status!=200){
      // Only a retryable status stays pending; a closed request can never
      // accept this report, so keep the terminal blocked for Direction.
      if(status==409||status==404){
        DeviceEnrollmentState review=enrollmentState_;
        review.phase=DeviceEnrollmentPhase::REVIEW_REQUIRED;
        if(saveEnrollmentState(review))return EnrollmentSyncEvent::REVIEW_REQUIRED;
      }
      return EnrollmentSyncEvent::NONE;
    }
    cJSON *json=cJSON_ParseWithOpts(response.c_str(),nullptr,true); if(!json)return EnrollmentSyncEvent::NONE;
    const char *result=textField(json,"result");
    const bool sameRequest=!strcmp(textField(json,"request_id"),enrollmentState_.requestId);
    const bool uncertain=!strcmp(enrollmentState_.failureCode,"TEMPLATE_STATE_UNCERTAIN")||
      !strcmp(enrollmentState_.failureCode,"SLOT_MAPPING_MISMATCH");
    if(uncertain&&sameRequest&&(!strcmp(result,"REVIEW_REQUIRED")||!strcmp(result,"REVIEW_RESOLVED"))){
      const char *reviewId=textField(json,"review_id");
      const char *reviewStatus=textField(json,"review_status");
      const char *failureCode=textField(json,"failure_code");
      const cJSON *templateField=cJSON_GetObjectItemCaseSensitive(json,"template_id");
      const bool hasKnownTemplate=cJSON_IsNumber(templateField)&&templateField->valuedouble>=1&&
        templateField->valuedouble<=127&&templateField->valuedouble==static_cast<double>(static_cast<uint8_t>(templateField->valuedouble));
      const bool unknownTemplate=cJSON_IsNull(templateField)||!templateField;
      const bool validReview=enrollmentUuid(reviewId)&&
        (!strcmp(failureCode,"TEMPLATE_STATE_UNCERTAIN")||!strcmp(failureCode,"MAPPING_CONFLICT")||
         !strcmp(failureCode,"STUDENT_UNAVAILABLE")||!strcmp(failureCode,"SLOT_MAPPING_MISMATCH"))&&
        (hasKnownTemplate||unknownTemplate)&&
        ((!strcmp(result,"REVIEW_REQUIRED")&&!strcmp(reviewStatus,"OPEN"))||
         (!strcmp(result,"REVIEW_RESOLVED")&&!strcmp(reviewStatus,"RESOLVED")));
      if(validReview){
        const bool reviewResolved=!strcmp(result,"REVIEW_RESOLVED");
        const uint8_t reviewTemplate=hasKnownTemplate?static_cast<uint8_t>(templateField->valuedouble):0;
        cJSON_Delete(json);
        if(reviewResolved)
          return clearEnrollmentState()?EnrollmentSyncEvent::REVIEW_RESOLVED:EnrollmentSyncEvent::NONE;
        DeviceEnrollmentState review=enrollmentState_;
        review.phase=DeviceEnrollmentPhase::REVIEW_REQUIRED;
        review.templateId=reviewTemplate;
        review.failureCode[0]='\0';
        return saveEnrollmentState(review)?EnrollmentSyncEvent::REVIEW_REQUIRED:EnrollmentSyncEvent::NONE;
      }
      cJSON_Delete(json); return EnrollmentSyncEvent::NONE;
    }
    const char *requestStatus=textField(json,"request_status");
    const cJSON *completedTemplateField=cJSON_GetObjectItemCaseSensitive(json,"template_id");
    const bool validCompletedTemplate=cJSON_IsNumber(completedTemplateField)&&
      completedTemplateField->valuedouble>=1&&completedTemplateField->valuedouble<=127&&
      completedTemplateField->valuedouble==static_cast<double>(static_cast<uint8_t>(completedTemplateField->valuedouble));
    const bool alreadyEnrolled=uncertain&&sameRequest&&!strcmp(result,"ALREADY_ENROLLED")&&
      !strcmp(requestStatus,"COMPLETED")&&validCompletedTemplate;
    if(alreadyEnrolled){
      const uint8_t id=static_cast<uint8_t>(completedTemplateField->valuedouble);
      cJSON_Delete(json);
      if(clearEnrollmentState()) { confirmedTemplateId=id; return EnrollmentSyncEvent::ENROLLED; }
      return EnrollmentSyncEvent::NONE;
    }
    const bool failed=!uncertain&&!strcmp(result,"FAILED")&&sameRequest&&
      !strcmp(textField(json,"failure_code"),enrollmentState_.failureCode);
    const bool closedRequest=!uncertain&&sameRequest&&
      (!strcmp(requestStatus,"EXPIRED")||!strcmp(requestStatus,"FAILED")||!strcmp(requestStatus,"COMPLETED"))&&
      (!strcmp(result,"REQUEST_CLOSED")||!strcmp(result,"REQUEST_EXPIRED")||!strcmp(result,"REQUEST_NOT_CLAIMED"));
    cJSON_Delete(json);
    if(failed&&clearEnrollmentState())return EnrollmentSyncEvent::FAILED;
    if(closedRequest&&clearEnrollmentState())return EnrollmentSyncEvent::FAILED;
  }
#else
  (void)confirmedTemplateId;
#endif
  return EnrollmentSyncEvent::NONE;
}

bool BackendManager::authenticateDevice() {
#if !BACKEND_MODE_MOCK && SMART_DEVICE_CONFIGURED
  if(!WiFi.isConnected())return false;
  cJSON *json=cJSON_CreateObject();if(!json)return false;
  cJSON_AddStringToObject(json,"email",SMART_DEVICE_EMAIL);
  cJSON_AddStringToObject(json,"password",SMART_DEVICE_PASSWORD);
  char *body=cJSON_PrintUnformatted(json);cJSON_Delete(json);if(!body)return false;
  String response;
  const int status=postJson(String(SMART_SUPABASE_URL)+"/auth/v1/token?grant_type=password",nullptr,body,response);
  memset(body,0,strlen(body));cJSON_free(body);
  if(status!=200)return false;
  json=cJSON_ParseWithOpts(response.c_str(),nullptr,true);if(!json)return false;
  const char *token=textField(json,"access_token");
  const cJSON *expiry=cJSON_GetObjectItemCaseSensitive(json,"expires_in");
  bool valid=strlen(token)>=32&&strlen(token)<sizeof(accessToken_)&&cJSON_IsNumber(expiry)&&expiry->valuedouble>60;
  if(valid){
    snprintf(accessToken_,sizeof(accessToken_),"%s",token);
    uint32_t seconds=static_cast<uint32_t>(min(expiry->valuedouble-30,3600.0));
    accessTokenExpiresAt_=millis()+seconds*1000UL;
  }
  cJSON_Delete(json);return valid;
#else
  return false;
#endif
}

int BackendManager::postAuthenticatedRpc(const char *body,String &response) {
  return postAuthenticatedFunction("device-attendance",body,response);
}

int BackendManager::postAuthenticatedFunction(const char *functionName,const char *body,String &response) {
#if !BACKEND_MODE_MOCK && SMART_DEVICE_CONFIGURED
  if(!functionName||!functionName[0]||!body)return -1;
  if(!accessToken_[0]||static_cast<int32_t>(millis()-accessTokenExpiresAt_)>=0){
    accessToken_[0]='\0';if(!authenticateDevice())return -1;
  }
  String url=String(SMART_SUPABASE_URL)+"/functions/v1/"+functionName;
  int status=postJson(url,(String("Bearer ")+accessToken_).c_str(),body,response);
  if(status==401){
    accessToken_[0]='\0';if(!authenticateDevice())return status;
    status=postJson(url,(String("Bearer ")+accessToken_).c_str(),body,response);
  }
  return status;
#else
  (void)functionName;(void)body;(void)response;return -1;
#endif
}

namespace {
int dayNameToWday(const char *day) {
  if(!day) return -1;
  if(!strcmp(day,"Dimanche")) return 0;
  if(!strcmp(day,"Lundi")) return 1;
  if(!strcmp(day,"Mardi")) return 2;
  if(!strcmp(day,"Mercredi")) return 3;
  if(!strcmp(day,"Jeudi")) return 4;
  if(!strcmp(day,"Vendredi")) return 5;
  if(!strcmp(day,"Samedi")) return 6;
  return -1;
}
int parseHmMinutes(const char *hm) {
  if(!hm||strlen(hm)<5||hm[2]!=':') return -1;
  const int h=(hm[0]-'0')*10+(hm[1]-'0');
  const int m=(hm[3]-'0')*10+(hm[4]-'0');
  if(h<0||h>23||m<0||m>59) return -1;
  return h*60+m;
}
void asciiUpperShort(const char *src, char *dst, size_t cap) {
  size_t n=0;
  for(const uint8_t *p=reinterpret_cast<const uint8_t*>(src?src:""); *p && n+1<cap; ) {
    uint8_t a=*p++;
    char ch=' ';
    if(a<0x80) {
      ch=(a>='a'&&a<='z')?(char)(a-32):((a>=0x20&&a<=0x7e)?(char)a:' ');
    } else if(a==0xc3 && *p) {
      uint8_t b=*p++;
      if(b>=0x80&&b<=0x84||b>=0xa0&&b<=0xa4) ch='A';
      else if(b==0x87||b==0xa7) ch='C';
      else if(b>=0x88&&b<=0x8b||b>=0xa8&&b<=0xab) ch='E';
      else if(b>=0x8c&&b<=0x8f||b>=0xac&&b<=0xaf) ch='I';
      else if(b==0x94||b==0x96||b==0xb4||b==0xb6) ch='O';
      else if(b>=0x99&&b<=0x9b||b>=0xb9&&b<=0xbb) ch='U';
    }
    if(ch!=' '||(n>0&&dst[n-1]!=' ')) dst[n++]=ch;
  }
  while(n>0&&dst[n-1]==' ') --n;
  dst[n]='\0';
}
}

bool BackendManager::formatIdleScheduleLine(uint32_t utcEpoch, char *out, size_t capacity) const {
  if(!out||capacity<2) return false;
  snprintf(out,capacity,"PAS DE COURS");
  if(!utcEpoch) return false;
  Preferences prefs;
  if(!prefs.begin("backend_cfg",true)) return false;
  const String cached=prefs.getString("timetable","");
  prefs.end();
  if(!cached.length()) return false;
  const time_t epoch=utcEpoch;
  struct tm nowTm{};
  gmtime_r(&epoch,&nowTm);
  const int nowWday=nowTm.tm_wday;
  const int nowMin=nowTm.tm_hour*60+nowTm.tm_min;
  static const char *dayLabels[]={"DIMANCHE","LUNDI","MARDI","MERCREDI","JEUDI","VENDREDI","SAMEDI"};

  int bestOffset=99, bestStart=9999, bestEnd=9999;
  char bestSubj[16]={};
  bool bestCurrent=false;

  int pos=0;
  const int len=cached.length();
  while(pos<len) {
    int nl=cached.indexOf('\n',pos);
    if(nl<0) nl=len;
    String line=cached.substring(pos,nl);
    pos=nl+1;
    int p1=line.indexOf('|'), p2=line.indexOf('|',p1+1), p3=line.indexOf('|',p2+1);
    if(p1<0||p2<0||p3<0) continue;
    int wd=line.substring(0,p1).toInt();
    int st=line.substring(p1+1,p2).toInt();
    int en=line.substring(p2+1,p3).toInt();
    String subj=line.substring(p3+1);
    if(wd<0||wd>6||st<0||en<=st||!subj.length()) continue;
    if(wd==nowWday && nowMin>=st && nowMin<en) {
      bestOffset=0; bestStart=st; bestEnd=en; bestCurrent=true;
      snprintf(bestSubj,sizeof(bestSubj),"%s",subj.c_str());
      break;
    }
    int offset=(wd-nowWday+7)%7;
    if(offset==0 && st<=nowMin) offset=7;
    if(offset<bestOffset || (offset==bestOffset && st<bestStart)) {
      bestOffset=offset; bestStart=st; bestEnd=en; bestCurrent=false;
      snprintf(bestSubj,sizeof(bestSubj),"%s",subj.c_str());
    }
  }
  if(bestOffset>7) return false;
  if(bestOffset==0) {
    const int t=bestCurrent?bestEnd:bestStart;
    char shortSubj[10]={};
    snprintf(shortSubj,sizeof(shortSubj),"%s",bestSubj);
    snprintf(out,capacity,"%s %02dh%02d",shortSubj,t/60,t%60);
  } else if(bestOffset==1) {
    snprintf(out,capacity,"DEMAIN %02dh%02d",bestStart/60,bestStart%60);
  } else {
    const int targetWday=(nowWday+bestOffset)%7;
    snprintf(out,capacity,"%s %02dh%02d",dayLabels[targetWday],bestStart/60,bestStart%60);
  }
  return true;
}

void BackendManager::synchronizeClock(RtcManager &clock) {
#if !BACKEND_MODE_MOCK && SMART_DEVICE_CONFIGURED
  if(mode_!=ProviderMode::SUPABASE||!WiFi.isConnected()||static_cast<int32_t>(millis()-nextClockSyncAt_)<0)return;
  nextClockSyncAt_=millis()+60000UL;
  char body[160];snprintf(body,sizeof(body),"{"action":"time","device_id":"%s"}",DEVICE_ID);
  String response;if(postAuthenticatedRpc(body,response)!=200)return;
  cJSON *json=cJSON_ParseWithOpts(response.c_str(),nullptr,true);if(!json)return;
  const cJSON *epoch=cJSON_GetObjectItemCaseSensitive(json,"server_epoch");
  const char *version=textField(json,"configuration_version");
  if(cJSON_IsNumber(epoch)&&epoch->valuedouble>=1704067200.0&&epoch->valuedouble<=4102444799.0&&
     uuidPattern(version)&&saveConfigurationVersion(version)&&clock.synchronizeUtc(static_cast<uint32_t>(epoch->valuedouble))){
     configurationStale_=false;
    nextClockSyncAt_=millis()+21600000UL;
    const cJSON *lessons=cJSON_GetObjectItemCaseSensitive(json,"lessons");
    if(cJSON_IsArray(lessons)) {
      String packed;
      const cJSON *item=nullptr;
      cJSON_ArrayForEach(item,lessons) {
        int wd=dayNameToWday(textField(item,"day"));
        int st=parseHmMinutes(textField(item,"start_time"));
        int en=parseHmMinutes(textField(item,"end_time"));
        char subj[12]={};
        asciiUpperShort(textField(item,"subject_name"),subj,sizeof(subj));
        if(wd>=0&&st>=0&&en>st&&subj[0]) {
          packed+=String(wd)+"|"+String(st)+"|"+String(en)+"|"+String(subj)+"\n";
        }
      }
      if(packed.length()) {
        Preferences prefs;
        if(prefs.begin("backend_cfg",false)) { prefs.putString("timetable",packed); prefs.end(); }
      }
    }
    Serial.println("Clock synchronized from authenticated backend UTC.");
  }
  cJSON_Delete(json);
#else
  (void)clock;
#endif
}

bool BackendManager::syncPending(AttendanceReply &reply,bool force) {
#if !BACKEND_MODE_MOCK && SMART_DEVICE_CONFIGURED
  if(mode_!=ProviderMode::SUPABASE||!WiFi.isConnected()||(!force&&static_cast<int32_t>(millis()-nextQueueSyncAt_)<0))return false;
  PendingAttendanceEvent event{};if(!queue_.peek(event))return false;
  nextQueueSyncAt_=millis()+retryDelayMs_;
  retryDelayMs_=min(retryDelayMs_*2,300000UL);
  const time_t epoch=event.scannedAt;struct tm parts{};gmtime_r(&epoch,&parts);
  char stamp[21];strftime(stamp,sizeof(stamp),"%Y-%m-%dT%H:%M:%SZ",&parts);
  if(strlen(event.configurationVersion)!=36) { if(!queue_.quarantine(event.eventId,"MAPPING_VERSION_REQUIRED")) return false; reply={AttendanceResult::REVIEW_REQUIRED,PreviousLessonStatus::UNKNOWN,"CONFIGURATION REQUISE"}; return true; }
  char body[380];const int size=snprintf(body,sizeof(body),
    "{"action":"attendance","device_id":"%s","template_id":%u,"event_id":"%s","scanned_at":"%s","configuration_version":"%s"}",
    DEVICE_ID,event.templateId,event.eventId,stamp,event.configurationVersion);
  if(size<0||size>=static_cast<int>(sizeof(body)))return false;
  String response; const int httpStatus=postAuthenticatedRpc(body,response);
  if(httpStatus==400||httpStatus==403||httpStatus==404||httpStatus==409||httpStatus==415){
    const bool configChanged=httpStatus==409 && (response.indexOf("CONFIGURATION_CHANGED")>=0 || response.indexOf("CONFIGURATION_CHANGED_REVIEW")>=0);
    bool rejected=false;
    if(httpStatus==409){
      cJSON *detail=cJSON_ParseWithOpts(response.c_str(),nullptr,true);
      if(detail){rejected=!strcmp(textField(detail,"result"),"REJECTED");cJSON_Delete(detail);}
    }
    const bool review=httpStatus==409 && !rejected;
    if(!queue_.quarantine(event.eventId,configChanged?"CONFIGURATION_CHANGED":(review?"DIRECTION_REVIEW":"PERMANENT_SERVER_REJECTION"))) return false;
    if(configChanged){configurationStale_=true;nextClockSyncAt_=millis();}
    reply={review?AttendanceResult::REVIEW_REQUIRED:AttendanceResult::REJECTED,PreviousLessonStatus::UNKNOWN,review?(configChanged?"CONFIGURATION MODIFIEE":"VOIR DIRECTION"):"EVENEMENT REFUSE"};
    retryDelayMs_=5000; nextQueueSyncAt_=millis()+1000; return true;
  }
  if(httpStatus!=200)return false;
  cJSON *json=cJSON_ParseWithOpts(response.c_str(),nullptr,true);if(!json)return false;
  const char *result=textField(json,"result");
  const bool confirmed=!strcmp(result,"CONFIRMED"),duplicate=!strcmp(result,"ALREADY_RECORDED"),review=!strcmp(result,"REVIEW_REQUIRED"),rejected=!strcmp(result,"REJECTED");
  const bool receipt=!strcmp(textField(json,"event_id"),event.eventId)&&
    cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(json,"durably_recorded"));
  if(!receipt||(!confirmed&&!duplicate&&!review&&!rejected)){cJSON_Delete(json);return false;}
  const char *previous=textField(json,"previous_status");
  const char *firstName=textField(json,"student_first_name");
  const char *msgKey=textField(json,"message_key");
  reply={confirmed?AttendanceResult::CONFIRMED:duplicate?AttendanceResult::DUPLICATE:review?AttendanceResult::REVIEW_REQUIRED:AttendanceResult::REJECTED,
    !strcmp(previous,"ABSENT")?PreviousLessonStatus::ABSENT:!strcmp(previous,"PRESENT")?PreviousLessonStatus::NO_ABSENCE:PreviousLessonStatus::UNKNOWN,
    confirmed?"PRESENCE CONFIRMEE":duplicate?"DEJA ENREGISTREE":review?"VOIR DIRECTION":"EVENEMENT REFUSE"};
  reply.accessReview=cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(json,"access_review"));
  snprintf(reply.studentFirstName,sizeof(reply.studentFirstName),"%s",firstName);
  snprintf(reply.messageKey,sizeof(reply.messageKey),"%s",msgKey);
  const bool durablePermanentRejection=rejected && !review;
  cJSON_Delete(json);
  if(durablePermanentRejection) {
    if(!queue_.quarantine(event.eventId,"PERMANENT_SERVER_REJECTION")) return false;
    retryDelayMs_=5000; nextQueueSyncAt_=millis()+1000;
    return true;
  }
  if(!queue_.acknowledge(event.eventId)){
    Serial.println("Server receipt received; local acknowledgement failed; event retained.");
  }
  retryDelayMs_=5000;nextQueueSyncAt_=millis()+1000;
  return true;
#else
  (void)reply;(void)force;return false;
#endif
}

AttendanceReply BackendManager::submitAttendance(const StudentRecord &s,uint32_t occurrence,const char *event,uint32_t scannedAt) {
#if BACKEND_MODE_MOCK
  (void)scannedAt;
  if(mode_!=ProviderMode::MOCK)return {AttendanceResult::UNAVAILABLE,PreviousLessonStatus::UNKNOWN,"SERVEUR INDISPONIBLE"};
  if(!s.authorized||!event||!event[0])return {AttendanceResult::REJECTED,PreviousLessonStatus::UNKNOWN,"PRESENCE REFUSEE"};
  for(uint8_t i=0;i<8;++i)if((eventIds_[i][0]&&!strcmp(eventIds_[i],event))||(occurrenceKeys_[i]==occurrence&&!strcmp(studentKeys_[i],s.studentKey)))return {AttendanceResult::DUPLICATE,PreviousLessonStatus::UNKNOWN,"PRESENCE DEJA SIMULEE"};
  snprintf(eventIds_[eventCursor_],sizeof(eventIds_[eventCursor_]),"%s",event);
  snprintf(studentKeys_[eventCursor_],sizeof(studentKeys_[eventCursor_]),"%s",s.studentKey);
  occurrenceKeys_[eventCursor_]=occurrence;eventCursor_=(eventCursor_+1)%8;
  return {AttendanceResult::CONFIRMED,PreviousLessonStatus::UNKNOWN,"PRESENCE TEST VALIDEE"};
#else
  (void)occurrence;
  if(mode_!=ProviderMode::SUPABASE||!scannedAt)return {AttendanceResult::UNAVAILABLE,PreviousLessonStatus::UNKNOWN,"HORLOGE OU CONFIGURATION ABSENTE"};
  // Persist BEFORE sending: a power loss after server commit remains retryable.
  if(configurationStale_||strlen(configurationVersion_)!=36)return {AttendanceResult::UNAVAILABLE,PreviousLessonStatus::UNKNOWN,"CONFIGURATION NON SYNCHRONISEE"};
  if(!queue_.enqueue(s.templateId,event,scannedAt,configurationVersion_))return {AttendanceResult::UNAVAILABLE,PreviousLessonStatus::UNKNOWN,"STOCKAGE INDISPONIBLE OU PLEIN"};
  AttendanceReply reply{};
  if(queue_.size()==1&&syncPending(reply,true))return reply;
  return {AttendanceResult::PENDING,PreviousLessonStatus::UNKNOWN,"SAUVEGARDE LOCALE; SYNC EN ATTENTE"};
#endif
}

