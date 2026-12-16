#include "backend_manager.h"
#include "config.h"
#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <string.h>

void BackendManager::begin(bool networkAvailable){
#if BACKEND_MODE_MOCK
  (void)networkAvailable;
  mode_=ProviderMode::MOCK;
  Serial.println("BACKEND=MOCK (DEVELOPPEMENT EXPLICITE): aucune presence transmise a Supabase.");
#elif SMART_DEVICE_CONFIGURED
  (void)networkAvailable;
  mode_=ProviderMode::SUPABASE;
  Serial.println("BACKEND=SUPABASE AUTH + RLS RPC: confirmation serveur requise; aucun succes hors ligne.");
#else
  (void)networkAvailable;
  mode_=ProviderMode::UNAVAILABLE;
  Serial.println("BACKEND=INDISPONIBLE: compte appareil, cles publiques et CA doivent etre configures; aucun mode MOCK implicite.");
#endif
}

const char *BackendManager::modeLabelFrench()const{
  if(mode_==ProviderMode::MOCK)return "MODE TEST HORS LIGNE";
  if(mode_==ProviderMode::SUPABASE)return "SUPABASE AUTH RLS";
  return "SERVEUR INDISPONIBLE";
}

bool BackendManager::selectMockEnrollment(const char *s){
  if(mode_!=ProviderMode::MOCK||!s)return false;
  if(!strcmp(s,"ME")) enrollment_={true,1,"MOCK-MARZAK","Marzak"};
  else if(!strcmp(s,"YASSER")) enrollment_={true,2,"MOCK-YASSER","Yasser"};
  else return false;
  return true;
}

bool BackendManager::resolveTemplate(uint16_t id,StudentRecord &out)const{
  if(id==1){out={1,mode_==ProviderMode::MOCK?"MOCK-MARZAK":"SERVER-RESOLVED","Marzak",true};return true;}
  if(id==2){out={2,mode_==ProviderMode::MOCK?"MOCK-YASSER":"SERVER-RESOLVED","Yasser",true};return true;}
  return false;
}

#if !BACKEND_MODE_MOCK && SMART_DEVICE_CONFIGURED
static bool appendJsonString(char *out,size_t capacity,size_t &used,const char *value){
  if(used+2>=capacity)return false;
  out[used++]='"';
  for(const unsigned char *p=(const unsigned char*)value;*p;++p){
    if(*p=='"'||*p=='\\'){
      if(used+2>=capacity)return false;
      out[used++]='\\';out[used++]=(char)*p;
    }else if(*p<0x20){
      if(used+6>=capacity)return false;
      const int written=snprintf(out+used,capacity-used,"\\u%04x",(unsigned)*p);
      if(written!=6)return false;used+=6;
    }else{
      if(used+1>=capacity)return false;out[used++]=(char)*p;
    }
  }
  if(used+2>capacity)return false;
  out[used++]='"';out[used]='\0';return true;
}

static String jsonStringField(const String &body,const char *key){
  String marker="\"";marker+=key;marker+="\"";
  const int keyAt=body.indexOf(marker);if(keyAt<0)return String();
  const int colon=body.indexOf(':',keyAt+marker.length());if(colon<0)return String();
  const int first=body.indexOf('"',colon+1);if(first<0)return String();
  const int last=body.indexOf('"',first+1);if(last<=first)return String();
  return body.substring(first+1,last);
}

static bool postJson(const String &url,const char *apikey,const char *authorization,const char *body,
                     int &status,String &response){
  WiFiClientSecure tls;
  tls.setCACert(SMART_SUPABASE_ROOT_CA);
  HTTPClient http;
  http.setConnectTimeout(2500);
  http.setTimeout(3500);
  http.setReuse(false);
  if(!http.begin(tls,url))return false;
  http.addHeader("Content-Type","application/json");
  http.addHeader("apikey",apikey);
  if(authorization&&authorization[0])http.addHeader("Authorization",authorization);
  status=http.POST((uint8_t*)body,strlen(body));
  if(status>0)response=http.getString();
  http.end();
  return status>0;
}
#endif

bool BackendManager::authenticateDevice(){
#if !BACKEND_MODE_MOCK && SMART_DEVICE_CONFIGURED
  if(!WiFi.isConnected())return false;
  char body[512]={};size_t used=0;
  const char prefix[]={"{\"email\":"};
  memcpy(body,prefix,sizeof(prefix)-1);used=sizeof(prefix)-1;
  if(!appendJsonString(body,sizeof(body),used,SMART_DEVICE_EMAIL))return false;
  const char between[]={",\"password\":"};
  if(used+sizeof(between)>=sizeof(body))return false;
  memcpy(body+used,between,sizeof(between)-1);used+=sizeof(between)-1;body[used]='\0';
  if(!appendJsonString(body,sizeof(body),used,SMART_DEVICE_PASSWORD))return false;
  if(used+2>=sizeof(body))return false;body[used++]='}';body[used]='\0';
  String url=SMART_SUPABASE_URL;url+="/auth/v1/token?grant_type=password";
  int status=0;String response;
  if(!postJson(url,SMART_SUPABASE_PUBLISHABLE_KEY,nullptr,body,status,response)||status<200||status>=300)return false;
  const String token=jsonStringField(response,"access_token");
  if(token.length()<32||token.length()>=sizeof(accessToken_))return false;
  memcpy(accessToken_,token.c_str(),token.length()+1);
  accessTokenExpiresAt_=millis()+3300000UL; // Refresh with five minutes of token lifetime remaining.
  return true;
#else
  return false;
#endif
}

int BackendManager::postAuthenticatedRpc(const char *body,String &response){
#if !BACKEND_MODE_MOCK && SMART_DEVICE_CONFIGURED
  if(!accessToken_[0]||(int32_t)(millis()-accessTokenExpiresAt_)>=0){
    accessToken_[0]='\0';accessTokenExpiresAt_=0;
    if(!authenticateDevice())return -1;
  }
  String url=SMART_SUPABASE_URL;url+="/rest/v1/rpc/device_submit_fingerprint_attendance";
  String authorization="Bearer ";authorization+=accessToken_;
  int status=0;
  if(!postJson(url,SMART_SUPABASE_PUBLISHABLE_KEY,authorization.c_str(),body,status,response))return -1;
  if(status==401){
    accessToken_[0]='\0';accessTokenExpiresAt_=0;
    if(!authenticateDevice())return status;
    authorization="Bearer ";authorization+=accessToken_;
    if(!postJson(url,SMART_SUPABASE_PUBLISHABLE_KEY,authorization.c_str(),body,status,response))return -1;
  }
  return status;
#else
  (void)body;(void)response;return -1;
#endif
}

AttendanceReply BackendManager::submitAttendance(const StudentRecord &s,uint32_t occurrence,const char *event){
#if BACKEND_MODE_MOCK
  (void)occurrence;
  if(mode_!=ProviderMode::MOCK)return {AttendanceResult::UNAVAILABLE,PreviousLessonStatus::UNKNOWN,"SERVEUR INDISPONIBLE"};
  if(!s.authorized||!event||!event[0])return {AttendanceResult::REJECTED,PreviousLessonStatus::UNKNOWN,"PRESENCE REFUSEE"};
  for(uint8_t i=0;i<8;++i)if((eventIds_[i][0]&&!strcmp(eventIds_[i],event))||(occurrenceKeys_[i]==occurrence&&!strcmp(studentKeys_[i],s.studentKey)))return {AttendanceResult::DUPLICATE,PreviousLessonStatus::UNKNOWN,"PRESENCE DEJA SIMULEE"};
  snprintf(eventIds_[eventCursor_],sizeof(eventIds_[eventCursor_]),"%s",event);
  snprintf(studentKeys_[eventCursor_],sizeof(studentKeys_[eventCursor_]),"%s",s.studentKey);
  occurrenceKeys_[eventCursor_]=occurrence;eventCursor_=(eventCursor_+1)%8;
  return {AttendanceResult::CONFIRMED,PreviousLessonStatus::UNKNOWN,"PRESENCE TEST VALIDEE"};
#else
  (void)occurrence;
  if(mode_!=ProviderMode::SUPABASE||!WiFi.isConnected())return {AttendanceResult::UNAVAILABLE,PreviousLessonStatus::UNKNOWN,"SERVEUR INDISPONIBLE"};
#if SMART_DEVICE_CONFIGURED
  if(!event||!event[0])return {AttendanceResult::UNAVAILABLE,PreviousLessonStatus::UNKNOWN,"IDENTIFIANT EVENEMENT ABSENT"};
  char body[192];
  const int length=snprintf(body,sizeof(body),"{\"p_device_id\":\"%s\",\"p_template_id\":%u,\"p_event_id\":\"%s\"}",DEVICE_ID,s.templateId,event);
  if(length<=0||length>=(int)sizeof(body))return {AttendanceResult::UNAVAILABLE,PreviousLessonStatus::UNKNOWN,"REQUETE INVALIDE"};
  String response;const int status=postAuthenticatedRpc(body,response);
  if(status<200||status>=300)return {AttendanceResult::UNAVAILABLE,PreviousLessonStatus::UNKNOWN,"SERVEUR INDISPONIBLE; PRESENCE NON CONFIRMEE"};
  const String result=jsonStringField(response,"result");
  const String previous=jsonStringField(response,"previous_status");
  const PreviousLessonStatus prior=previous=="ABSENT"?PreviousLessonStatus::ABSENT:
    previous=="PRESENT"?PreviousLessonStatus::NO_ABSENCE:PreviousLessonStatus::UNKNOWN;
  if(result=="CONFIRMED")return {AttendanceResult::CONFIRMED,prior,"PRESENCE VALIDEE PAR SUPABASE"};
  if(result=="ALREADY_RECORDED")return {AttendanceResult::DUPLICATE,prior,"PRESENCE DEJA ENREGISTREE"};
  if(result=="PENDING"&&response.indexOf("\"durably_queued\":true")>=0)
    return {AttendanceResult::PENDING,prior,"EVENEMENT STOCKE LOCALEMENT; SYNC EN ATTENTE"};
  if(result=="REJECTED")return {AttendanceResult::REJECTED,prior,"PRESENCE REFUSEE PAR LE SERVEUR"};
  return {AttendanceResult::UNAVAILABLE,PreviousLessonStatus::UNKNOWN,"REPONSE SERVEUR INVALIDE; PRESENCE NON CONFIRMEE"};
#else
  return {AttendanceResult::UNAVAILABLE,PreviousLessonStatus::UNKNOWN,"CONFIGURATION APPAREIL ABSENTE"};
#endif
#endif
}
