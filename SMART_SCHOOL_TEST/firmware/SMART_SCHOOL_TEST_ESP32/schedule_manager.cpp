#include "schedule_manager.h"
#include "config.h"

static const Lesson testLessons[]={{"FRANCAIS","SALLE TEST",480,630},{"MATHEMATIQUES","SALLE TEST",630,720},{"PHYSIQUE","SALLE TEST",840,930},{"ARABE","SALLE TEST",930,1020}};
void ScheduleManager::begin(){
#if BACKEND_MODE_MOCK
 mode_=ProviderMode::MOCK;Serial.println("Emploi du temps TEST uniquement (valeurs exemple TEST-CLASS-01).");
#else
 mode_=ProviderMode::UNAVAILABLE;Serial.println("Aucun emploi du temps: API du site non implemente.");
#endif
}
bool ScheduleManager::getCurrentOrNext(const DateTime &now,Lesson &out,uint8_t &index)const{
 if(mode_!=ProviderMode::MOCK)return false;
 // Example test schedule, Monday-Friday; deliberately not presented as school data.
 if(now.dayOfTheWeek()==0||now.dayOfTheWeek()==6)return false;
 const uint16_t minute=now.hour()*60+now.minute();
 for(uint8_t i=0;i<sizeof(testLessons)/sizeof(testLessons[0]);++i){if(minute<testLessons[i].endMinute){out=testLessons[i];index=i;return true;}}
 return false;
}
uint32_t ScheduleManager::occurrenceKey(uint32_t date,uint8_t i)const{return date*10UL+(uint32_t)i+1;}
const char *ScheduleManager::modeLabelFrench()const{return mode_==ProviderMode::MOCK?"COURS TEST":"AUCUN COURS PREVU";}
