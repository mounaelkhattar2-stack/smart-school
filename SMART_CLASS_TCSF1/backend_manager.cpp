#include "backend_manager.h"
#include "config.h"
#include <string.h>

void BackendManager::begin(bool networkAvailable){
#if BACKEND_MODE_MOCK
  (void)networkAvailable;mode_=ProviderMode::MOCK;
  Serial.println("BACKEND=MOCK: donnees de test locales, aucune connexion Supabase declaree.");
#else
  (void)networkAvailable;mode_=ProviderMode::UNAVAILABLE;
  Serial.println("Backend indisponible: endpoint appareil securise non implemente.");
#endif
}
const char *BackendManager::modeLabelFrench()const{return mode_==ProviderMode::MOCK?"MODE TEST HORS LIGNE":"SERVEUR INDISPONIBLE";}
bool BackendManager::selectMockEnrollment(const char *s){
  if(mode_!=ProviderMode::MOCK||!s)return false;
  if(!strcmp(s,"ME")) enrollment_={true,1,"MOCK-MARZAK","Marzak"};
  else if(!strcmp(s,"YASSER")) enrollment_={true,2,"MOCK-YASSER","Yasser"};
  else return false;
  return true;
}
bool BackendManager::resolveTemplate(uint16_t id,StudentRecord &out)const{
  if(mode_!=ProviderMode::MOCK)return false;
  if(id==1)out={1,"MOCK-MARZAK","Marzak",true};
  else if(id==2)out={2,"MOCK-YASSER","Yasser",true};
  else return false;return true;
}
AttendanceReply BackendManager::submitMockAttendance(const StudentRecord &s,uint32_t occurrence,const char *event){
  if(mode_!=ProviderMode::MOCK)return {AttendanceResult::UNAVAILABLE,PreviousLessonStatus::UNKNOWN,"SERVEUR INDISPONIBLE"};
  if(!s.authorized||!event||!event[0])return {AttendanceResult::REJECTED,PreviousLessonStatus::UNKNOWN,"PRESENCE REFUSEE"};
  for(uint8_t i=0;i<8;++i)if((eventIds_[i][0]&&!strcmp(eventIds_[i],event))||(occurrenceKeys_[i]==occurrence&&!strcmp(studentKeys_[i],s.studentKey)))return {AttendanceResult::DUPLICATE,PreviousLessonStatus::UNKNOWN,"PRESENCE DEJA SIMULEE"};
  snprintf(eventIds_[eventCursor_],sizeof(eventIds_[eventCursor_]),"%s",event);
  snprintf(studentKeys_[eventCursor_],sizeof(studentKeys_[eventCursor_]),"%s",s.studentKey);
  occurrenceKeys_[eventCursor_]=occurrence;eventCursor_=(eventCursor_+1)%8;
  return {AttendanceResult::CONFIRMED,PreviousLessonStatus::UNKNOWN,"PRESENCE TEST VALIDEE"};
}
