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

void BackendManager::begin(bool networkAvailable) {
  (void)networkAvailable;
#if BACKEND_MODE_MOCK
  mode_=ProviderMode::MOCK;
  Serial.println("BACKEND=MOCK: no school attendance transmitted or persisted.");
#elif SMART_DEVICE_CONFIGURED
  if (!queue_.begin()) {
    Serial.println("Queue storage unavailable; attendance blocked, existing storage preserved.");
    mode_=ProviderMode::UNAVAILABLE; return;
  }
  mode_=ProviderMode::SUPABASE;
  loadConfigurationVersion();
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
  if(!strcmp(s,"ME"))enrollment_={true,1,"MOCK-MARZAK","Marzak"};
  else if(!strcmp(s,"YASSER"))enrollment_={true,2,"MOCK-YASSER","Yasser"};
  else return false;
  return true;
}

bool BackendManager::resolveTemplate(uint16_t id,StudentRecord &out) const {
#if BACKEND_MODE_MOCK
  if(id==1){out={1,"MOCK-MARZAK","Marzak",true};return true;}
  if(id==2){out={2,"MOCK-YASSER","Yasser",true};return true;}
#else
  // Recognition is not identity authorization. Only the server mapping can
  // authorize a real student; no production names/IDs are inferred locally.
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

static int postJson(const String &url,const char *authorization,const char *body,String &response) {
  if(!url.startsWith("https://")||!SMART_SUPABASE_ROOT_CA[0])return -1;
  WiFiClientSecure tls; tls.setCACert(SMART_SUPABASE_ROOT_CA);
  HTTPClient http; http.setConnectTimeout(2500); http.setTimeout(3500); http.setReuse(false);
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
#if !BACKEND_MODE_MOCK && SMART_DEVICE_CONFIGURED
  if(!accessToken_[0]||static_cast<int32_t>(millis()-accessTokenExpiresAt_)>=0){
    accessToken_[0]='\0';if(!authenticateDevice())return -1;
  }
  String url=String(SMART_SUPABASE_URL)+"/functions/v1/device-attendance";
  int status=postJson(url,(String("Bearer ")+accessToken_).c_str(),body,response);
  if(status==401){
    accessToken_[0]='\0';if(!authenticateDevice())return status;
    status=postJson(url,(String("Bearer ")+accessToken_).c_str(),body,response);
  }
  return status;
#else
  (void)body;(void)response;return -1;
#endif
}

void BackendManager::synchronizeClock(RtcManager &clock) {
#if !BACKEND_MODE_MOCK && SMART_DEVICE_CONFIGURED
  if(mode_!=ProviderMode::SUPABASE||!WiFi.isConnected()||static_cast<int32_t>(millis()-nextClockSyncAt_)<0)return;
  nextClockSyncAt_=millis()+60000UL;
  char body[160];snprintf(body,sizeof(body),"{\"action\":\"time\",\"device_id\":\"%s\"}",DEVICE_ID);
  String response;if(postAuthenticatedRpc(body,response)!=200)return;
  cJSON *json=cJSON_ParseWithOpts(response.c_str(),nullptr,true);if(!json)return;
  const cJSON *epoch=cJSON_GetObjectItemCaseSensitive(json,"server_epoch");
  const char *version=textField(json,"configuration_version");
  if(cJSON_IsNumber(epoch)&&epoch->valuedouble>=1704067200.0&&epoch->valuedouble<=4102444799.0&&
     uuidPattern(version)&&saveConfigurationVersion(version)&&clock.synchronizeUtc(static_cast<uint32_t>(epoch->valuedouble))){
     configurationStale_=false;
    nextClockSyncAt_=millis()+21600000UL;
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
    "{\"action\":\"attendance\",\"device_id\":\"%s\",\"template_id\":%u,\"event_id\":\"%s\",\"scanned_at\":\"%s\",\"configuration_version\":\"%s\"}",
    DEVICE_ID,event.templateId,event.eventId,stamp,event.configurationVersion);
  if(size<0||size>=static_cast<int>(sizeof(body)))return false;
  String response; const int httpStatus=postAuthenticatedRpc(body,response);
  if(httpStatus==400||httpStatus==403||httpStatus==404||httpStatus==409||httpStatus==415){
    const bool configChanged=httpStatus==409 && (response.indexOf("CONFIGURATION_CHANGED")>=0 || response.indexOf("CONFIGURATION_CHANGED_REVIEW")>=0);
    if(!queue_.quarantine(event.eventId,configChanged?"CONFIGURATION_CHANGED":(httpStatus==409?"DIRECTION_REVIEW":"PERMANENT_SERVER_REJECTION"))) return false;
    if(configChanged){configurationStale_=true;nextClockSyncAt_=millis();}
    reply={httpStatus==409?AttendanceResult::REVIEW_REQUIRED:AttendanceResult::REJECTED,PreviousLessonStatus::UNKNOWN,httpStatus==409?(configChanged?"CONFIGURATION MODIFIEE":"VOIR DIRECTION"):"EVENEMENT REFUSE"};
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
  reply={confirmed?AttendanceResult::CONFIRMED:duplicate?AttendanceResult::DUPLICATE:review?AttendanceResult::REVIEW_REQUIRED:AttendanceResult::REJECTED,
    !strcmp(previous,"ABSENT")?PreviousLessonStatus::ABSENT:!strcmp(previous,"PRESENT")?PreviousLessonStatus::NO_ABSENCE:PreviousLessonStatus::UNKNOWN,
    confirmed?"PRESENCE CONFIRMEE":duplicate?"DEJA ENREGISTREE":review?"VOIR DIRECTION":"EVENEMENT REFUSE"};
  reply.accessReview=cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(json,"access_review"));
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
