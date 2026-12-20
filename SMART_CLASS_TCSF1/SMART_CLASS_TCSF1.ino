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
static bool scanLatched=false;
static uint32_t lastIdleRefresh=0;
static uint32_t lastEventAt=0;
static uint32_t lastSensorErrorUiAt=0;
static EnrollmentRequest pending={false,0,nullptr,nullptr};
static uint8_t armedDeleteId=0;
static uint32_t deleteArmedAt=0;
static char armedRecoveryEvent[37]={};
static uint32_t recoveryArmedAt=0;

static const char *attendanceResultName(AttendanceResult result){
  switch(result){
    case AttendanceResult::CONFIRMED:return "CONFIRMED";
    case AttendanceResult::DUPLICATE:return "DUPLICATE";
    case AttendanceResult::PENDING:return "PENDING";
    case AttendanceResult::REVIEW_REQUIRED:return "REVIEW_REQUIRED";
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
  if(backend.pendingCount())snprintf(row2,sizeof(row2),"SYNC EN ATTENTE: %u",backend.pendingCount());
  else snprintf(row2,sizeof(row2),rtc.utcNow()?"POSEZ LE DOIGT":"HORLOGE: SYNC...");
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
  uint32_t scannedAt=0;
#if !BACKEND_MODE_MOCK
  scannedAt=rtc.utcNow();
  if(!scannedAt){display.displayShowMessage("HORLOGE NON SYNC","SCAN NON SAUVE",LCD_ERROR);hardware.buzzerError();finishFeedback(false);return;}
#endif
  char event[37];createEventId(event,sizeof(event));
  AttendanceReply reply=attendance.record(student,occurrence,event,scannedAt);
  Serial.printf("Attendance result=%s; pending=%u; mode=%s\n",attendanceResultName(reply.result),backend.pendingCount(),backend.modeLabelFrench());
  switch(reply.result){
    case AttendanceResult::CONFIRMED:{
#if BACKEND_MODE_MOCK
      display.displayShowMessage("MODE TEST","NON SYNCHRONISE",LCD_MESSAGE);
      Serial.println("MOCK attendance simulated; no server confirmation.");
      finishFeedback(false);
#else
      display.displayShowMessage("PRESENCE VALIDEE",reply.accessReview?"VOIR DIRECTION":"Entrez",LCD_SUCCESS);hardware.buzzerSuccess();finishFeedback(true);
#endif
      break;
    }
    case AttendanceResult::DUPLICATE:
#if BACKEND_MODE_MOCK
      display.displayShowMessage("DOUBLON TEST","NON SYNCHRONISE",LCD_MESSAGE);
      Serial.println("MOCK duplicate; no server record.");finishFeedback(false);
#else
      display.displayShowMessage("DEJA ENREGISTRE","COURS ACTUEL",LCD_DUPLICATE);Serial.println("ALREADY_RECORDED: ce cours ne sera pas recompte.");hardware.buzzerDuplicate();finishFeedback(true);
#endif
      break;
    case AttendanceResult::PENDING: display.displayShowMessage("EN ATTENTE SYNC","NON CONFIRMEE",LCD_MESSAGE);Serial.println("PENDING: enregistrement local en attente de synchronisation, non confirme par Supabase.");hardware.buzzerPending();finishFeedback(false);break;
    case AttendanceResult::REVIEW_REQUIRED: display.displayShowMessage("RETOUR A VALIDER","VOIR DIRECTION",LCD_MESSAGE);Serial.println("REVIEW_REQUIRED: validation Direction requise avant un nouvel enregistrement.");hardware.buzzerPreviousAbsence();finishFeedback(false);break;
    case AttendanceResult::REJECTED: display.displayShowMessage("PRESENCE REFUSEE","VOIR SITE WEB",LCD_REJECTED);hardware.buzzerUnauthorized();finishFeedback(false);break;
    default: display.displayShowMessage("SCAN NON SAUVE",reply.message,LCD_ERROR);hardware.buzzerError();finishFeedback(false);break;
  }
  if(reply.result==AttendanceResult::CONFIRMED&&reply.accessReview){
    display.displayShowMessage("PRESENCE VALIDEE","A REVOIR DIR.",LCD_MESSAGE);hardware.setLeds(true,true);hardware.buzzerPreviousAbsence();lastEventAt=millis();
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
  if(!strcmp(cmd,"HELP")){Serial.println("Commands: HELP, STATUS, SETCLOCK, ENROLL ME|YASSER, CANCEL, SCHEDULE, DELETE <1-4>, CONFIRM DELETE <1-4>, RECOVER <event_uuid>, CONFIRM RECOVER <event_uuid>");return;}
  if(!strcmp(cmd,"SETCLOCK")){if(rtc.synchronizeFromBuildTime()){display.displayShowMessage("HORLOGE REGLEE","HEURE LOCALE PC",LCD_SUCCESS);}else{Serial.println("Reglage impossible: DS3231 absent ou horodatage de build invalide.");display.displayShowMessage("ERREUR HORLOGE","VERIFIEZ DS3231",LCD_ERROR);}return;}
  if(!strcmp(cmd,"STATUS")){printSystemStatus(display,fingerprint,rtc,attendance,hardware);Serial.printf("WiFi: %s; backend: %s; pending: %u; quarantined: %u; UTC ready: %s\n",network.statusFrench(),backend.modeLabelFrench(),backend.pendingCount(),backend.quarantinedCount(),rtc.utcNow()?"YES":"NO");return;}
  if(!strcmp(cmd,"SCHEDULE")){showIdle();return;}
  if(!strcmp(cmd,"CANCEL")){backend.clearEnrollment();pending={false,0,nullptr,nullptr};Serial.println("Enrollment request cancelled.");display.displayShowMessage("DEMANDE ANNULEE","MODE TEST",LCD_MESSAGE);return;}
  if(!strncmp(cmd,"ENROLL ",7)){if(backend.selectMockEnrollment(cmd+7)){pending=backend.pendingEnrollment();Serial.printf("TEST enrollment selected: %s, sensor ID %u. Press GPIO32.\n",pending.displayName,pending.templateId);display.displayShowMessage("DEMANDE TEST",pending.displayName,LCD_MESSAGE);}else{Serial.println("Selection refused. Use ENROLL ME or ENROLL YASSER in MOCK mode.");display.displayShowMessage("DEMANDE REFUSEE","VOIR SITE WEB",LCD_ERROR);}return;}
  unsigned id=0;char extra=0;
  if(sscanf(cmd,"DELETE %u %c",&id,&extra)==1&&id>=1&&id<=4){armedDeleteId=(uint8_t)id;deleteArmedAt=millis();Serial.printf("Deletion armed for sensor slot %u; confirm exact command within 15 seconds.\n",id);display.displayShowMessage("SUPPRIMER ?", "CONFIRMEZ CONSOLE",LCD_MESSAGE);return;}
  if(sscanf(cmd,"CONFIRM DELETE %u %c",&id,&extra)==1&&id>=1&&id<=4&&armedDeleteId==id&&deleteArmedAt&&millis()-deleteArmedAt<=15000){armedDeleteId=0;deleteArmedAt=0;uint8_t result=fingerprint.deleteTemplate((uint8_t)id);bool ok=result==FINGERPRINT_OK;Serial.printf("Slot %u deletion %s; code=%u\n",id,ok?"confirmed":"failed",result);display.displayShowMessage(ok?"MODELE SUPPRIME":"SUPPRESSION ECHEC",ok?"ID CAPTEUR":"VOIR CONSOLE",ok?LCD_SUCCESS:LCD_ERROR);return;}
  if(!strncmp(cmd,"RECOVER ",8)&&strlen(cmd+8)==36){snprintf(armedRecoveryEvent,sizeof(armedRecoveryEvent),"%s",cmd+8);recoveryArmedAt=millis();Serial.println("Quarantined event recovery armed; confirm exact event UUID within 15 seconds.");display.displayShowMessage("RECUPERER ?","CONFIRMEZ CONSOLE",LCD_MESSAGE);return;}
  if(!strncmp(cmd,"CONFIRM RECOVER ",16)&&strlen(cmd+16)==36&&recoveryArmedAt&&millis()-recoveryArmedAt<=15000&&!strcmp(armedRecoveryEvent,cmd+16)){const bool ok=backend.recoverQuarantined(cmd+16);armedRecoveryEvent[0]='\0';recoveryArmedAt=0;Serial.printf("Quarantined event recovery %s.\n",ok?"confirmed":"failed");display.displayShowMessage(ok?"EVENEMENT REACTIVE":"RECUPERATION ECHEC",ok?"SYNC EN ATTENTE":"VOIR CONSOLE",ok?LCD_SUCCESS:LCD_ERROR);return;}
  if(!strncmp(cmd,"CONFIRM DELETE",14)){armedDeleteId=0;deleteArmedAt=0;Serial.println("Deletion confirmation invalid or expired; template retained.");display.displayShowMessage("CONFIRMATION","INVALIDE",LCD_ERROR);return;}
  Serial.println("Unknown command. Type HELP.");
}

void setup(){
  Serial.begin(SERIAL_BAUD);delay(300);hardware.begin();
  Serial.println("====================================\nSMART SCHOOL TCSF1\n====================================");
  display.begin();rtc.begin();fingerprint.begin();network.begin();backend.begin(network.connected());schedule.begin();attendance.begin(backend);
#if BACKEND_MODE_MOCK
  if(!rtc.ready())display.displayShowMessage("HORLOGE A REGLER","PRESENCE BLOQUEE",LCD_ERROR);
#else
  if(!rtc.utcNow())display.displayShowMessage("HORLOGE: SYNC...","CONNEXION REQUISE",LCD_MESSAGE);
#endif
  else if(fingerprint.ready())showIdle();
  else display.displayShowMessage("CAPTEUR ABSENT","VOIR CONSOLE",LCD_ERROR);
  Serial.printf("Backend: %s. HELP pour commandes.\n",backend.modeLabelFrench());
}

void loop(){
  char command[64];while(commandReader.readLine(command,sizeof(command)))handleCommand(command);
  hardware.updateButtons();
  if(hardware.takeEnrollPress())beginEnrollment();
  hardware.updateBuzzer();network.update();display.update();
  if(!enrollmentActive&&!scanLatched&&millis()-lastEventAt>6500){
    backend.synchronizeClock(rtc);
    AttendanceReply synced{};
    if(backend.syncPending(synced)){
      const bool accepted=synced.result==AttendanceResult::CONFIRMED||synced.result==AttendanceResult::DUPLICATE;
      display.displayShowMessage(accepted?"SYNC CONFIRMEE":"SYNC REFUSEE",accepted?"PRESENCE EN LIGNE":"VOIR DIRECTION",accepted?LCD_SUCCESS:LCD_REJECTED);
      if(accepted)hardware.buzzerSuccess();else hardware.buzzerUnauthorized();
      finishFeedback(accepted);
    }
  }
  if(armedDeleteId&&millis()-deleteArmedAt>15000){armedDeleteId=0;deleteArmedAt=0;Serial.println("Deletion request expired; template retained.");}
  if(recoveryArmedAt&&millis()-recoveryArmedAt>15000){armedRecoveryEvent[0]='\0';recoveryArmedAt=0;Serial.println("Quarantined event recovery expired; event retained.");}
  if(millis()-lastEventAt>6500&&display.state()!=LCD_IDLE&& !enrollmentActive){hardware.setLeds(false,false);showIdle();}
  if(display.state()==LCD_IDLE&&millis()-lastIdleRefresh>1000){showIdle();lastIdleRefresh=millis();}
  if(enrollmentActive||!fingerprint.ready()){delay(10);return;}
  const uint8_t image=fingerprint.scan();
  if(image==FINGERPRINT_NOFINGER)scanLatched=false;
  if(image==FINGERPRINT_OK&&!scanLatched){
    scanLatched=true; // One event per touch; network retries keep the same UUID.
    display.displayShowMessage("DOIGT DETECTE","LECTURE...",LCD_MESSAGE);
    const uint8_t code=fingerprint.convertAndSearch();
    if(code==FINGERPRINT_OK){
      display.displayShowMessage("EMPREINTE RECONNUE","ATTENDEZ...",LCD_MESSAGE);
      lastEventAt=millis();
      attendanceAction(fingerprint.matchedId());
    }else if(code==FINGERPRINT_NOTFOUND){
      display.displayShowMessage("EMPREINTE","INCONNUE",LCD_REJECTED);hardware.buzzerUnauthorized();hardware.setLeds(false,true);lastEventAt=millis();
    }else if(code!=FINGERPRINT_NOFINGER){
      Serial.printf("AS608 search failed code=%u\n",code);
      display.displayShowMessage("ERREUR CAPTEUR","REESSAYEZ",LCD_ERROR);hardware.buzzerError();hardware.setLeds(false,true);lastEventAt=millis();
    }
  }
  else if(image!=FINGERPRINT_NOFINGER&&image!=FINGERPRINT_OK&&millis()-lastSensorErrorUiAt>=2000){
    Serial.printf("AS608 image scan failed code=%u; feedback throttled.\n",image);
    display.displayShowMessage("ERREUR CAPTEUR","VERIFIEZ LIAISON",LCD_ERROR);
    hardware.buzzerError();hardware.setLeds(false,true);lastSensorErrorUiAt=millis();lastEventAt=millis();
  }
  delay(25);
}
