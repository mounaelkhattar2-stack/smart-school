#include "config.h"
#include "hardware.h"
#include "display_manager.h"
#include "fingerprint_manager.h"
#include "rtc_manager.h"
#include "attendance_manager.h"
#include "network_manager.h"
#include "backend_manager.h"
#include "schedule_manager.h"
#include "diagnostics.h"
#include <esp_system.h>
#include <string.h>

Hardware hardware;
DisplayManager display;
FingerprintManager fingerprint;
RtcManager rtc;
AttendanceManager attendance;
SchoolNetworkManager network;
BackendManager backend;
ScheduleManager schedule;
SerialCommandReader commandReader;

static bool enrollmentActive=false;
static uint32_t lastIdleRefresh=0;
static uint32_t lastEventAt=0;
static uint32_t lastSensorErrorUiAt=0;
static EnrollmentRequest pending={false,0,nullptr,nullptr};
static uint8_t armedDeleteId=0;
static uint32_t deleteArmedAt=0;

static const char *attendanceResultName(AttendanceResult result){
  switch(result){
    case AttendanceResult::CONFIRMED:return "CONFIRMED";
    case AttendanceResult::DUPLICATE:return "DUPLICATE";
    case AttendanceResult::PENDING:return "PENDING";
    case AttendanceResult::REJECTED:return "REJECTED";
    default:return "UNAVAILABLE";
  }
}

static void createEventId(char *out,size_t size){
  uint8_t raw[16];
  for(uint8_t i=0;i<16;i+=4){const uint32_t word=esp_random();memcpy(raw+i,&word,4);}
  raw[6]=(raw[6]&0x0f)|0x40;
  raw[8]=(raw[8]&0x3f)|0x80;
  snprintf(out,size,"%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
    (unsigned)raw[0],(unsigned)raw[1],(unsigned)raw[2],(unsigned)raw[3],
    (unsigned)raw[4],(unsigned)raw[5],(unsigned)raw[6],(unsigned)raw[7],
    (unsigned)raw[8],(unsigned)raw[9],(unsigned)raw[10],(unsigned)raw[11],
    (unsigned)raw[12],(unsigned)raw[13],(unsigned)raw[14],(unsigned)raw[15]);
}

static void showEnrollProgress(FingerprintProgress p,uint8_t id){
  switch(p){
    case FingerprintProgress::FIRST_CAPTURE: display.displaySetEnrollmentScreen(LCD_ENROLL_FIRST,"INSCRIPTION","POSEZ VOTRE DOIGT");break;
    case FingerprintProgress::REMOVE_FOR_SECOND: display.displaySetEnrollmentScreen(LCD_ENROLL_REMOVE,"EMPREINTE 1/2","RETIREZ LE DOIGT");break;
    case FingerprintProgress::SECOND_CAPTURE: display.displaySetEnrollmentScreen(LCD_ENROLL_SECOND,"EMPREINTE 1/2","REPOSEZ LE DOIGT");break;
    case FingerprintProgress::TEMPLATE_SAVED: display.displayShowMessage("EMPREINTE ENREG.","VERIFICATION...",LCD_SUCCESS);Serial.printf("Verified template in protected slot %u\n",id);delay(800);break;
    case FingerprintProgress::ERROR: display.displayShowMessage("ERREUR CAPTEUR","VOIR CONSOLE",LCD_ERROR);break;
  }
}

static void showIdle(){
  if(!display.ready())return;
#if BACKEND_MODE_MOCK
  if(!rtc.ready()){display.displayShowIdle("HORLOGE A REGLER",backend.modeLabelFrench());return;}
  DateTime now=rtc.now();static const char *days[]={"Dim","Lun","Mar","Mer","Jeu","Ven","Sam"};
  char row1[32];snprintf(row1,sizeof(row1),"%s %02u/%02u %02u:%02u",days[now.dayOfTheWeek()],now.day(),now.month(),now.hour(),now.minute());
  Lesson lesson;uint8_t idx=0;char row2[48];
  if(schedule.getCurrentOrNext(now,lesson,idx))snprintf(row2,sizeof(row2),"%s %02uh%02u",lesson.subject,lesson.endMinute/60,lesson.endMinute%60);
  else snprintf(row2,sizeof(row2),"AUCUN COURS PREVU");
#else
  char row1[32];char row2[48];
  snprintf(row1,sizeof(row1),"SMART SCHOOL");
  snprintf(row2,sizeof(row2),"COURS: VERIF. SERV.");
#endif
  display.displayShowIdle(row1,row2);
}

static void finishFeedback(bool success){hardware.setLeds(success,!success);hardware.updateBuzzer();lastEventAt=millis();}
static void attendanceAction(uint16_t templateId){
  StudentRecord student{};
  if(!backend.resolveTemplate(templateId,student)){Serial.printf("Unknown/unmapped sensor template %u; no identity assigned.\n",templateId);display.displayShowMessage("EMPREINTE","INCONNUE",LCD_REJECTED);hardware.buzzerUnauthorized();finishFeedback(false);return;}
  uint32_t occurrence=0;
#if BACKEND_MODE_MOCK
  if(!rtc.ready()){display.displayShowMessage("HORLOGE A REGLER","PRESENCE NON SAUV.",LCD_ERROR);hardware.buzzerError();finishFeedback(false);return;}
  DateTime now=rtc.now();Lesson lesson;uint8_t lessonIndex=0;
  if(!schedule.getCurrentOrNext(now,lesson,lessonIndex)||now.hour()*60+now.minute()>=lesson.endMinute){display.displayShowMessage("AUCUN COURS","PRESENCE NON SAUV.",LCD_ERROR);hardware.buzzerError();finishFeedback(false);return;}
  if(now.hour()*60+now.minute()<lesson.startMinute){display.displayShowMessage("COURS PAS COMMENCE","PRESENCE NON SAUV.",LCD_MESSAGE);hardware.setLeds(false,false);lastEventAt=millis();return;}
#if BACKEND_MODE_MOCK
  occurrence=schedule.occurrenceKey(rtc.dateKey(),lessonIndex);
#endif
#endif
  char event[37];createEventId(event,sizeof(event));
  AttendanceReply reply=attendance.record(student,occurrence,event);
  Serial.printf("Attendance result=%s (%u) student=%s class=%s event=%s mode=%s\n",attendanceResultName(reply.result),(unsigned)reply.result,student.studentKey,CLASS_ID,event,backend.modeLabelFrench());
  switch(reply.result){
    case AttendanceResult::CONFIRMED:{char greeting[32];snprintf(greeting,sizeof(greeting),"Bonjour %s",student.displayName);display.displayShowMessage(greeting,"Entrez",LCD_SUCCESS);hardware.buzzerSuccess();finishFeedback(true);break;}
    case AttendanceResult::DUPLICATE: display.displayShowMessage("DEJA ENREGISTRE","COURS ACTUEL",LCD_DUPLICATE);Serial.println("ALREADY_RECORDED: ce cours ne sera pas recompte.");hardware.buzzerDuplicate();finishFeedback(true);break;
    case AttendanceResult::PENDING: display.displayShowMessage("EN ATTENTE SYNC","NON CONFIRMEE",LCD_MESSAGE);Serial.println("PENDING: enregistrement local en attente de synchronisation, non confirme par Supabase.");hardware.buzzerPending();finishFeedback(false);break;
    case AttendanceResult::REJECTED: display.displayShowMessage("PRESENCE REFUSEE","VOIR SITE WEB",LCD_REJECTED);hardware.buzzerUnauthorized();finishFeedback(false);break;
    default: display.displayShowMessage("SERVEUR INDISP.","NON CONFIRMEE",LCD_ERROR);hardware.buzzerError();finishFeedback(false);break;
  }
  if(reply.result==AttendanceResult::CONFIRMED&&reply.previousLesson==PreviousLessonStatus::ABSENT){
    char greeting[32];snprintf(greeting,sizeof(greeting),"Bonjour %s",student.displayName);display.displayShowMessage(greeting,"ABSENT: VOIR DIR.",LCD_MESSAGE);hardware.setLeds(true,true);hardware.buzzerPreviousAbsence();lastEventAt=millis();
  }
}

static void beginEnrollment(){
  lastEventAt=millis();
  if(!pending.pending){Serial.println("No pending authorized enrollment request.");display.displayShowMessage("AUCUNE DEMANDE","INSCRIPTION REFUSEE",LCD_ERROR);hardware.buzzerError();return;}
  if(!fingerprint.ready()){display.displayShowMessage("CAPTEUR ABSENT","INSCRIPTION STOP",LCD_ERROR);return;}
  Serial.printf("TEST enrollment for %s; capture one finger twice; slot %u.\n",pending.displayName,pending.templateId);
  enrollmentActive=true;const bool ok=fingerprint.enrollStudent(pending.templateId,showEnrollProgress);enrollmentActive=false;
  if(ok){display.displayShowMessage("INSCRIPTION OK",pending.displayName,LCD_SUCCESS);hardware.buzzerEnrollmentSuccess();hardware.setLeds(true,false);backend.clearEnrollment();pending={false,0,nullptr,nullptr};}
  else{display.displayShowMessage("INSCRIPTION ECHEC","EMPLACEMENT GARDE",LCD_ERROR);hardware.buzzerError();hardware.setLeds(false,true);}
  lastEventAt=millis();
}

static void handleCommand(const char *cmd){
  lastEventAt=millis();
  if(!strcmp(cmd,"HELP")){Serial.println("Commands: HELP, STATUS, SETCLOCK, ENROLL ME|YASSER, CANCEL, SCHEDULE, DELETE <1-4>, CONFIRM DELETE <1-4>");return;}
  if(!strcmp(cmd,"SETCLOCK")){if(rtc.synchronizeFromBuildTime()){display.displayShowMessage("HORLOGE REGLEE","HEURE LOCALE PC",LCD_SUCCESS);}else{Serial.println("Reglage impossible: DS3231 absent ou horodatage de build invalide.");display.displayShowMessage("ERREUR HORLOGE","VERIFIEZ DS3231",LCD_ERROR);}return;}
  if(!strcmp(cmd,"STATUS")){printSystemStatus(display,fingerprint,rtc,attendance,hardware);Serial.printf("WiFi: %s; backend: %s; schedule: %s\n",network.statusFrench(),backend.modeLabelFrench(),schedule.modeLabelFrench());return;}
  if(!strcmp(cmd,"SCHEDULE")){showIdle();return;}
  if(!strcmp(cmd,"CANCEL")){backend.clearEnrollment();pending={false,0,nullptr,nullptr};Serial.println("Enrollment request cancelled.");display.displayShowMessage("DEMANDE ANNULEE","MODE TEST",LCD_MESSAGE);return;}
  if(!strncmp(cmd,"ENROLL ",7)){if(backend.selectMockEnrollment(cmd+7)){pending=backend.pendingEnrollment();Serial.printf("TEST enrollment selected: %s, sensor ID %u. Press GPIO32.\n",pending.displayName,pending.templateId);display.displayShowMessage("DEMANDE TEST",pending.displayName,LCD_MESSAGE);}else{Serial.println("Selection refused. Use ENROLL ME or ENROLL YASSER in MOCK mode.");display.displayShowMessage("DEMANDE REFUSEE","VOIR SITE WEB",LCD_ERROR);}return;}
  unsigned id=0;char extra=0;
  if(sscanf(cmd,"DELETE %u %c",&id,&extra)==1&&id>=1&&id<=4){armedDeleteId=(uint8_t)id;deleteArmedAt=millis();Serial.printf("Deletion armed for sensor slot %u; confirm exact command within 15 seconds.\n",id);display.displayShowMessage("SUPPRIMER ?", "CONFIRMEZ CONSOLE",LCD_MESSAGE);return;}
  if(sscanf(cmd,"CONFIRM DELETE %u %c",&id,&extra)==1&&id>=1&&id<=4&&armedDeleteId==id&&deleteArmedAt&&millis()-deleteArmedAt<=15000){armedDeleteId=0;deleteArmedAt=0;uint8_t result=fingerprint.deleteTemplate((uint8_t)id);bool ok=result==FINGERPRINT_OK;Serial.printf("Slot %u deletion %s; code=%u\n",id,ok?"confirmed":"failed",result);display.displayShowMessage(ok?"MODELE SUPPRIME":"SUPPRESSION ECHEC",ok?"ID CAPTEUR":"VOIR CONSOLE",ok?LCD_SUCCESS:LCD_ERROR);return;}
  if(!strncmp(cmd,"CONFIRM DELETE",14)){armedDeleteId=0;deleteArmedAt=0;Serial.println("Deletion confirmation invalid or expired; template retained.");display.displayShowMessage("CONFIRMATION","INVALIDE",LCD_ERROR);return;}
  Serial.println("Unknown command. Type HELP.");
}

void setup(){
  Serial.begin(SERIAL_BAUD);delay(300);hardware.begin();
  Serial.println("====================================\nSMART SCHOOL TCSF1\n====================================");
  display.begin();rtc.begin();fingerprint.begin();network.begin();backend.begin(network.connected());schedule.begin();attendance.begin(backend);
  if(!rtc.ready())display.displayShowMessage("HORLOGE A REGLER","PRESENCE BLOQUEE",LCD_ERROR);
  else if(fingerprint.ready())showIdle();
  else display.displayShowMessage("CAPTEUR ABSENT","VOIR CONSOLE",LCD_ERROR);
  Serial.println("Mode MOCK explicite; aucune liaison Supabase. HELP pour commandes.");
}

void loop(){
  char command[64];while(commandReader.readLine(command,sizeof(command)))handleCommand(command);
  hardware.updateButtons();
  if(hardware.takeEnrollPress())beginEnrollment();
  hardware.updateBuzzer();network.update();display.update();
  if(armedDeleteId&&millis()-deleteArmedAt>15000){armedDeleteId=0;deleteArmedAt=0;Serial.println("Deletion request expired; template retained.");}
  if(millis()-lastEventAt>6500&&display.state()!=LCD_IDLE&& !enrollmentActive){hardware.setLeds(false,false);showIdle();}
  if(display.state()==LCD_IDLE&&millis()-lastIdleRefresh>1000){showIdle();lastIdleRefresh=millis();}
  if(enrollmentActive||!fingerprint.ready()){delay(10);return;}
  const uint8_t image=fingerprint.scan();
  if(image==FINGERPRINT_OK){const uint8_t code=fingerprint.convertAndSearch();if(code==FINGERPRINT_OK)attendanceAction(fingerprint.matchedId());else if(code==FINGERPRINT_NOTFOUND){display.displayShowMessage("EMPREINTE","INCONNUE",LCD_REJECTED);hardware.buzzerUnauthorized();hardware.setLeds(false,true);lastEventAt=millis();}else if(code!=FINGERPRINT_NOFINGER){display.displayShowMessage("ERREUR CAPTEUR","REESSAYEZ",LCD_ERROR);hardware.buzzerError();hardware.setLeds(false,true);lastEventAt=millis();}}
  else if(image!=FINGERPRINT_NOFINGER&&millis()-lastSensorErrorUiAt>=2000){
    Serial.printf("AS608 image scan failed code=%u; feedback throttled.\n",image);
    display.displayShowMessage("ERREUR CAPTEUR","VERIFIEZ LIAISON",LCD_ERROR);
    hardware.buzzerError();hardware.setLeds(false,true);lastSensorErrorUiAt=millis();lastEventAt=millis();
  }
  delay(25);
}
