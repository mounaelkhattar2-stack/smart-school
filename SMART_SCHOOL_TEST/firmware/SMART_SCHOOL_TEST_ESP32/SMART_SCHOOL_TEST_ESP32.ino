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
static uint8_t infoPage=0;
static bool scanLatched=false;
static uint32_t lastIdleRefresh=0;
static uint32_t lastEventAt=0;
static uint32_t lastSensorErrorUiAt=0;
static EnrollmentRequest pending={false,0,nullptr,nullptr};
static uint8_t armedDeleteId=0;
static uint32_t deleteArmedAt=0;
static char armedRecoveryEvent[37]={};
static uint32_t recoveryArmedAt=0;
static char exportedEvent[37]={};
static char releaseEvent[37]={};
static uint32_t releaseArmedAt=0;

static bool handleQueueCommand(const char *cmd){
  auto &queue=backend.attendanceQueue();
  if(!strcmp(cmd,"QUEUE LIST")){
    char id[37];
    for(uint8_t i=0;queue.quarantineId(i,id,sizeof(id));++i) Serial.printf("QUARANTINED %s\n",id);
    for(uint8_t i=0;queue.archiveId(i,id,sizeof(id));++i) Serial.printf("ARCHIVED %s\n",id);
    Serial.println("Queue listing complete."); return true;
  }
  if(strncmp(cmd,"QUEUE ",6) && strncmp(cmd,"CONFIRM RELEASE ",16)) return false;
  bool ok=false;
  if(!strncmp(cmd,"QUEUE ARCHIVE ",14) && strlen(cmd+14)==36) ok=queue.archive(cmd+14);
  else if(!strncmp(cmd,"QUEUE RESTORE ",14) && strlen(cmd+14)==36) ok=queue.restoreArchived(cmd+14);
  else if(!strncmp(cmd,"QUEUE EXPORT ",13) && strlen(cmd+13)==36){
    exportedEvent[0]='\0';
    ok=queue.exportArchived(cmd+13,Serial);
    if(ok) memcpy(exportedEvent,cmd+13,37);
  }else if(!strncmp(cmd,"QUEUE RELEASE ",14) && strlen(cmd+14)==36){
    releaseArmedAt=0;
    if(!strcmp(exportedEvent,cmd+14)){
      memcpy(releaseEvent,cmd+14,37); releaseArmedAt=millis();
      Serial.println("Confirm only after saving the exported record externally: CONFIRM RELEASE <event_uuid>");
      return true;
    }
  }else if(!strncmp(cmd,"CONFIRM RELEASE ",16) && strlen(cmd+16)==36){
    if(releaseArmedAt && millis()-releaseArmedAt<=15000 && !strcmp(releaseEvent,cmd+16) &&
       !strcmp(exportedEvent,cmd+16)) ok=queue.releaseArchived(cmd+16);
    releaseArmedAt=0; releaseEvent[0]='\0'; exportedEvent[0]='\0';
  }
  Serial.println(ok?"Queue operation complete.":"Queue operation refused or storage unavailable.");
  return true;
}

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

static uint8_t enrollmentStepNumber=1;
static uint8_t enrollmentStepTotal=5;

static void showEnrollProgress(FingerprintProgress p,uint8_t id){
  char step[20];
  snprintf(step,sizeof(step),"EMPREINTE %u/%u",(unsigned)enrollmentStepNumber,(unsigned)enrollmentStepTotal);
  switch(p){
    case FingerprintProgress::CHECKING_SLOT: display.displaySetEnrollmentScreen(LCD_ENROLL_FIRST,"VERIFICATION","EMPLACEMENT LIBRE");break;
    case FingerprintProgress::FIRST_CAPTURE: display.displaySetEnrollmentScreen(LCD_ENROLL_FIRST,step,"POSEZ VOTRE DOIGT");break;
    case FingerprintProgress::CHECKING_DUPLICATE: display.displaySetEnrollmentScreen(LCD_ENROLL_FIRST,"VERIFICATION","DOUBLON ?");break;
    case FingerprintProgress::REMOVE_FOR_SECOND: display.displaySetEnrollmentScreen(LCD_ENROLL_REMOVE,"RETIREZ LE DOIGT","PUIS REPOSEZ");break;
    case FingerprintProgress::SECOND_CAPTURE: display.displaySetEnrollmentScreen(LCD_ENROLL_SECOND,step,"REPOSEZ LE DOIGT");break;
    case FingerprintProgress::SAVING_TEMPLATE: display.displaySetEnrollmentScreen(LCD_ENROLL_SECOND,"ENREGISTREMENT","CAPTEUR AS608");break;
    case FingerprintProgress::VERIFYING_TEMPLATE: display.displaySetEnrollmentScreen(LCD_ENROLL_SECOND,"VERIFICATION","MODELE STOCKE");break;
    case FingerprintProgress::TEMPLATE_SAVED: display.displayShowMessage("EMPREINTE ENREG.","VERIFICATION...",LCD_SUCCESS);Serial.printf("Verified template in protected slot %u\n",id);delay(800);break;
    case FingerprintProgress::ERROR: display.displayShowMessage("ERREUR CAPTEUR","VOIR CONSOLE",LCD_ERROR);break;
  }
}

static const char *enrollmentFailureCode(FingerprintEnrollmentResult result){
  switch(result){
    case FingerprintEnrollmentResult::FINGER_ALREADY_REGISTERED:return "FINGERPRINT_EXISTS";
    case FingerprintEnrollmentResult::SAME_FINGER_NOT_RECOGNIZED:return "INCOMPLETE_ENROLLMENT";
    case FingerprintEnrollmentResult::INVALID_CAPTURE:return "INVALID_CAPTURE";
    case FingerprintEnrollmentResult::CAPTURE_TIMEOUT:
    case FingerprintEnrollmentResult::FINGER_MISMATCH:return "INCOMPLETE_ENROLLMENT";
    case FingerprintEnrollmentResult::NO_FREE_SLOT:return "NO_SLOT_AVAILABLE";
    case FingerprintEnrollmentResult::MAX_TEMPLATES_REACHED:return "MAX_TEMPLATES_REACHED";
    case FingerprintEnrollmentResult::SLOT_MAPPING_MISMATCH:return "SLOT_MAPPING_MISMATCH";
    case FingerprintEnrollmentResult::STORE_FAILED:
    case FingerprintEnrollmentResult::VERIFICATION_FAILED:return "TEMPLATE_STATE_UNCERTAIN";
    default:return "SENSOR_COMMUNICATION";
  }
}

static const char *enrollmentResultLabel(FingerprintEnrollmentResult result){
  switch(result){
    case FingerprintEnrollmentResult::SUCCESS:return "SUCCESS";
    case FingerprintEnrollmentResult::SENSOR_NOT_READY:return "SENSOR_NOT_READY";
    case FingerprintEnrollmentResult::SENSOR_AUTH_FAILED:return "SENSOR_AUTH_FAILED";
    case FingerprintEnrollmentResult::INDEX_READ_FAILED:return "INDEX_READ_FAILED";
    case FingerprintEnrollmentResult::NO_FREE_SLOT:return "NO_FREE_SLOT";
    case FingerprintEnrollmentResult::CAPTURE_TIMEOUT:return "CAPTURE_TIMEOUT";
    case FingerprintEnrollmentResult::SENSOR_COMMUNICATION_ERROR:return "SENSOR_COMMUNICATION_ERROR";
    case FingerprintEnrollmentResult::INVALID_CAPTURE:return "INVALID_CAPTURE";
    case FingerprintEnrollmentResult::FINGER_ALREADY_REGISTERED:return "FINGER_ALREADY_REGISTERED";
    case FingerprintEnrollmentResult::FINGERPRINT_SEARCH_FAILED:return "FINGERPRINT_SEARCH_FAILED";
    case FingerprintEnrollmentResult::SAME_FINGER_NOT_RECOGNIZED:return "SAME_FINGER_NOT_RECOGNIZED";
    case FingerprintEnrollmentResult::FINGER_MISMATCH:return "FINGER_MISMATCH";
    case FingerprintEnrollmentResult::STORE_FAILED:return "STORE_FAILED";
    case FingerprintEnrollmentResult::VERIFICATION_FAILED:return "VERIFICATION_FAILED";
    case FingerprintEnrollmentResult::SLOT_MAPPING_MISMATCH:return "SLOT_MAPPING_MISMATCH";
    case FingerprintEnrollmentResult::MAX_TEMPLATES_REACHED:return "MAX_TEMPLATES_REACHED";
  }
  return "UNKNOWN";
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
  const uint32_t utc=rtc.utcNow();
  if(utc){
    const time_t t=utc;struct tm tm{};gmtime_r(&t,&tm);
    static const char *days[]={"Dim","Lun","Mar","Mer","Jeu","Ven","Sam"};
    snprintf(row1,sizeof(row1),"%s %02d/%02d %02d:%02d",days[tm.tm_wday],tm.tm_mday,tm.tm_mon+1,tm.tm_hour,tm.tm_min);
    backend.formatIdleScheduleLine(utc,row2,sizeof(row2));
  }else{
    snprintf(row1,sizeof(row1),"SMART SCHOOL");
    snprintf(row2,sizeof(row2),"HORLOGE: SYNC...");
  }
#endif
  display.displayShowIdle(row1,row2);
}

static void finishFeedback(bool success){hardware.setLeds(success,!success);hardware.updateBuzzer();lastEventAt=millis();}
static void attendanceAction(uint16_t templateId){
  StudentRecord student{};
  if(!backend.resolveTemplate(templateId,student)){Serial.printf("Unknown/unmapped sensor template %u; no identity assigned.\n",templateId);display.displayShowMessage("EMPREINTE","INCONNU",LCD_REJECTED);hardware.buzzerUnauthorized();finishFeedback(false);return;}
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
      { const char *who=reply.studentFirstName[0]?reply.studentFirstName:"PRESENCE";
        display.displayShowMessage(who,reply.accessReview?"VOIR DIRECTION":"ENTREE OK",LCD_SUCCESS);hardware.buzzerSuccess();finishFeedback(true); }
#endif
      break;
    }
    case AttendanceResult::DUPLICATE:
#if BACKEND_MODE_MOCK
      display.displayShowMessage("DOUBLON TEST","NON SYNCHRONISE",LCD_MESSAGE);
      Serial.println("MOCK duplicate; no server record.");finishFeedback(false);
#else
      { const char *who=reply.studentFirstName[0]?reply.studentFirstName:"PRESENCE";
        display.displayShowMessage(who,"DEJA ENREGISTRE",LCD_DUPLICATE);Serial.println("ALREADY_RECORDED: ce cours ne sera pas recompte.");hardware.buzzerDuplicate();finishFeedback(true); }
#endif
      break;
    case AttendanceResult::PENDING: display.displayShowMessage("SCAN ENREGISTRE","EN ATTENTE",LCD_MESSAGE);Serial.println("PENDING: enregistrement local en attente de synchronisation, non confirme par Supabase.");hardware.buzzerPending();finishFeedback(false);break;
    case AttendanceResult::REVIEW_REQUIRED: display.displayShowMessage(reply.previousLesson==PreviousLessonStatus::ABSENT?"ABSENT":(reply.studentFirstName[0]?reply.studentFirstName:"BLOQUE"),"VOIR DIRECTION",LCD_MESSAGE);Serial.println("REVIEW_REQUIRED: validation Direction requise avant un nouvel enregistrement.");hardware.buzzerPreviousAbsence();finishFeedback(false);break;
    case AttendanceResult::REJECTED:
      { const bool noClass=!strcmp(reply.messageKey,"NO_ACTIVE_LESSON");
        const bool unknown=!strcmp(reply.messageKey,"UNKNOWN_TEMPLATE");
        const char *who=(!unknown&&reply.studentFirstName[0])?reply.studentFirstName:"EMPREINTE";
        display.displayShowMessage(who,noClass?"PAS DE COURS":unknown?"INCONNU":"REFUSE",LCD_REJECTED);hardware.buzzerUnauthorized();finishFeedback(false); }
      break;
    default: display.displayShowMessage("SCAN NON SAUVE",reply.message,LCD_ERROR);hardware.buzzerError();finishFeedback(false);break;
  }
  if(reply.result==AttendanceResult::CONFIRMED&&reply.accessReview){
    display.displayShowMessage("PRESENCE VALIDEE","A REVOIR DIR.",LCD_MESSAGE);hardware.setLeds(true,true);hardware.buzzerPreviousAbsence();lastEventAt=millis();
  }
}

static DuplicateVerdict authorizeEnrollmentDuplicate(uint8_t matchedTemplateId,uint8_t &templateCount,uint8_t &templateLimit){
  templateCount=0;
  templateLimit=0;
  const DeviceEnrollmentState state=backend.deviceEnrollmentState();
  if(state.phase!=DeviceEnrollmentPhase::SENSOR_ACTIVE)return DuplicateVerdict::NOT_AUTHORIZED;
  const EnrollmentDuplicateVerdict verdict=
    backend.authorizeEnrollmentDuplicate(state.requestId,matchedTemplateId,templateCount,templateLimit);
  if(verdict==EnrollmentDuplicateVerdict::ALLOWED)return DuplicateVerdict::AUTHORIZED;
  if(verdict==EnrollmentDuplicateVerdict::MAX_TEMPLATES_REACHED)return DuplicateVerdict::MAX_TEMPLATES;
  return DuplicateVerdict::NOT_AUTHORIZED;
}

static SlotCheckVerdict reconcileEnrollmentSlots(const uint8_t sensorBitmap[16]){
  // A failed mapping refresh is UNAVAILABLE, never an empty server list: the
  // sensor picture cannot be confirmed, so the write must not start.
  if(!backend.refreshMappedTemplateSlots())return SlotCheckVerdict::UNAVAILABLE;
  bool mismatch=false;
  if(!backend.reconcileTemplateSlots(sensorBitmap,mismatch))return SlotCheckVerdict::UNAVAILABLE;
  return mismatch?SlotCheckVerdict::MISMATCH:SlotCheckVerdict::OK;
}

static void beginEnrollment(){
  lastEventAt=millis();
#if !TEST_ENROLLMENT_ENABLED
  Serial.println("TEST enrollment is disabled in this build. No sensor write was started.");
  display.displayShowMessage("TEST ENROLL OFF","CONFIG REQUIRED",LCD_ERROR);
  return;
#endif
#if !BACKEND_MODE_MOCK
  // A refusal notice from a previous attempt must never colour this attempt.
  backend.setEnrollmentMaxTemplatesNotice(0,0,0);
  const DeviceEnrollmentState state=backend.deviceEnrollmentState();
  if(state.phase!=DeviceEnrollmentPhase::CLAIMED){
    const bool waiting=state.phase==DeviceEnrollmentPhase::SENSOR_ACTIVE||state.phase==DeviceEnrollmentPhase::COMPLETE_PENDING||state.phase==DeviceEnrollmentPhase::FAILURE_PENDING||state.phase==DeviceEnrollmentPhase::REVIEW_REQUIRED;
    Serial.println(waiting?"Enrollment result is safely pending server acknowledgement.":"No claimed Direction enrollment request is ready.");
    if(state.phase==DeviceEnrollmentPhase::REVIEW_REQUIRED){
      Serial.println("Direction must resolve the open sensor review before any new enrollment can start.");
      display.displayShowMessage("VOIR DIRECTION","EMPLACEMENT GARDE",LCD_ERROR);
      hardware.buzzerError();lastEventAt=millis();return;
    }
    display.displayShowMessage(waiting?(state.phase==DeviceEnrollmentPhase::SENSOR_ACTIVE?"VOIR DIRECTION":"INSCRIPTION EN ATTENTE"):"AUCUNE DEMANDE",waiting?(state.phase==DeviceEnrollmentPhase::SENSOR_ACTIVE?"EMPLACEMENT GARDE":"SERVEUR REQUIS"):"SERVEUR REQUIS",waiting?LCD_MESSAGE:LCD_ERROR);
    if(!waiting)hardware.buzzerError();
    return;
  }
  if(!fingerprint.ready()){display.displayShowMessage("CAPTEUR ABSENT","INSCRIPTION STOP",LCD_ERROR);hardware.buzzerError();return;}
  // Re-validate with the server before touching the sensor. A claim that
  // expired or was replaced while the operator waited must not write a
  // template the server can no longer accept for mapping.
  const EnrollmentClaimCheck check=backend.refreshEnrollmentClaim();
  if(check!=EnrollmentClaimCheck::CONFIRMED){
    if(check==EnrollmentClaimCheck::CLEARED){
      Serial.println("Enrollment claim was lost, expired, replaced or blocked by the server; sensor was not started.");
      display.displayShowMessage("DEMANDE EXPIREE","NOUVELLE DEMANDE",LCD_ERROR);
    }else if(check==EnrollmentClaimCheck::AT_TEMPLATE_LIMIT){
      const uint8_t count=backend.enrollmentTemplateCount(),limit=backend.enrollmentTemplateLimit();
      char lcd[18];
      if(limit>=1&&limit<=5)snprintf(lcd,sizeof(lcd),"MAX TEMPLATES %u/%u",(unsigned)count,(unsigned)limit);
      else snprintf(lcd,sizeof(lcd),"MAX TEMPLATES");
      // Close the claim through `fail` so it cannot sit at CLAIMED forever. This
      // code is not reviewable, so no operator review is opened: nothing was
      // written to the sensor.
      const bool stored=backend.queueEnrollmentFailure(state.requestId,"MAX_TEMPLATES_REACHED");
      backend.setEnrollmentMaxTemplatesNotice(count,limit,0);
      Serial.printf("AS608 enrollment refused before any capture: the server reports %u template(s) against an authorized maximum of %u. No sixth template can be enrolled; the sensor was not opened. Server failure report %s.\n",(unsigned)count,(unsigned)limit,stored?"saved":"not saved");
      display.displayShowMessage(lcd,"AUCUN 6E GABARIT",LCD_REJECTED);
      hardware.setLeds(false,true);
    }else{
      Serial.println("Enrollment claim could not be confirmed with the server; sensor was not started.");
      display.displayShowMessage("SERVEUR JOIGNABLE ?","CAPTEUR NON TOUCHE",LCD_ERROR);
    }
    hardware.buzzerError();lastEventAt=millis();return;
  }
  if(!backend.markEnrollmentSensorStarted(state.requestId)){
    Serial.println("Enrollment request could not be durably marked before sensor operation; sensor was not started.");
    display.displayShowMessage("NVS INDISPONIBLE","CAPTEUR NON TOUCHE",LCD_ERROR);hardware.buzzerError();return;
  }
  enrollmentActive=true;
  uint8_t actualTemplateId=0;
  const uint8_t templateCount=backend.enrollmentTemplateCount();
  const uint8_t templateLimit=backend.enrollmentTemplateLimit();
  enrollmentStepTotal=templateLimit>=1&&templateLimit<=5?templateLimit:5;
  enrollmentStepNumber=templateCount<enrollmentStepTotal?static_cast<uint8_t>(templateCount+1):enrollmentStepTotal;
  const FingerprintEnrollmentResult result=fingerprint.enrollFirstAvailable(actualTemplateId,templateCount,showEnrollProgress,authorizeEnrollmentDuplicate,reconcileEnrollmentSlots);
  enrollmentActive=false;
  if(result==FingerprintEnrollmentResult::SUCCESS&&actualTemplateId>=1&&actualTemplateId<=127){
    if(backend.queueEnrollmentCompletion(state.requestId,actualTemplateId)){
      Serial.printf("AS608 stored and verified; request %s, actual slot %u saved for server confirmation.\n",state.requestId,actualTemplateId);
      display.displayShowMessage("EMPREINTE VERIFIEE","SYNC SERVEUR...",LCD_MESSAGE);
    }else{
      Serial.printf("AS608 slot %u verified, but enrollment result could not be saved in NVS. Slot retained, no delete or overwrite.\n",actualTemplateId);
      display.displayShowMessage("EMPLACEMENT GARDE","NVS A VERIFIER",LCD_ERROR);hardware.buzzerError();hardware.setLeds(false,true);
    }
  }else{
    // Nothing was written when the pre-write reconciliation could not reach the
    // server. Return the request to CLAIMED so the operator can retry; this is
    // not an uncertain sensor state and must not open a review.
    if(result==FingerprintEnrollmentResult::SLOT_CHECK_UNAVAILABLE){
      const bool restored=backend.abortEnrollmentSensorStart(state.requestId);
      Serial.println("Server mapping list unavailable; the AS608 was not written. Retry when the server is reachable.");
      display.displayShowMessage("SERVEUR JOIGNABLE ?","CAPTEUR NON TOUCHE",LCD_ERROR);
      if(!restored){Serial.println("NVS could not restore the claimed phase; keeping the request blocked for review.");}
      hardware.buzzerError();hardware.setLeds(false,true);lastEventAt=millis();return;
    }
    const char *failure=enrollmentFailureCode(result);
    // A student at the server-authorized maximum is refused explicitly, never as
    // a generic duplicate. Nothing was written, so the report is a plain `fail`
    // with the server's own count and limit, and the LCD shows the exact ratio.
    if(result==FingerprintEnrollmentResult::MAX_TEMPLATES_REACHED){
      uint8_t count=fingerprint.maxTemplatesCount(),limit=fingerprint.maxTemplatesLimit();
      if(count==0||limit<1||limit>5){
        // Fall back to the claim numbers only when the duplicate receipt did not
        // carry usable values; never invent a limit.
        count=backend.enrollmentTemplateCount();limit=backend.enrollmentTemplateLimit();
      }
      const bool stored=backend.queueEnrollmentFailure(state.requestId,failure);
      backend.setEnrollmentMaxTemplatesNotice(count,limit,fingerprint.maxTemplatesMatchedSlot());
      char lcd[18];
      if(limit>=1&&limit<=5)snprintf(lcd,sizeof(lcd),"MAX TEMPLATES %u/%u",(unsigned)count,(unsigned)limit);
      else snprintf(lcd,sizeof(lcd),"MAX TEMPLATES");
      Serial.printf("AS608 enrollment refused: %u template(s) already active against an authorized maximum of %u. No sixth template was written and no existing template was modified. Server failure report %s.\n",
        (unsigned)count,(unsigned)limit,stored?"saved":"not saved");
      if(fingerprint.maxTemplatesMatchedSlot())Serial.printf("The presented finger matched existing slot %u, which belongs to this student; cross-student templates are still refused.\n",fingerprint.maxTemplatesMatchedSlot());
      display.displayShowMessage(lcd,"AUCUN 6E GABARIT",LCD_REJECTED);
      hardware.buzzerError();hardware.setLeds(false,true);
      lastEventAt=millis();return;
    }
    const bool uncertain=!strcmp(failure,"TEMPLATE_STATE_UNCERTAIN");
    // StoreFailed/VerificationFailed happen after storeModel, so a template may
    // already occupy the slot. Never report those through `fail`: re-read the
    // sensor and report the real slot through `complete`, which opens the
    // operator review. If the slot cannot be identified, block locally.
    if(uncertain){
      uint8_t occupiedSlot=0;
      if(fingerprint.lastEnrollmentSlotOccupied(occupiedSlot)){
        actualTemplateId=occupiedSlot;
        if(backend.queueEnrollmentCompletion(state.requestId,actualTemplateId)){
          Serial.printf("AS608 %s; slot %u is occupied and will be reported through completion for Direction review.\n",enrollmentResultLabel(result),actualTemplateId);
          display.displayShowMessage("EMPLACEMENT DOUTEUX","VERIFIEZ CAPTEUR",LCD_ERROR);hardware.buzzerError();hardware.setLeds(false,true);
          lastEventAt=millis();return;
        }
      }
      // No trustworthy slot: keep the request open and block the terminal so
      // nothing is overwritten and no misleading report is sent.
      Serial.printf("AS608 %s; the written slot could not be identified. Sensor untouched; Direction must inspect it.\n",enrollmentResultLabel(result));
      display.displayShowMessage("VOIR DIRECTION","EMPLACEMENT GARDE",LCD_ERROR);hardware.buzzerError();hardware.setLeds(false,true);
      lastEventAt=millis();return;
    }
    if(result==FingerprintEnrollmentResult::SLOT_MAPPING_MISMATCH){
      // The sensor and the server disagree before any write. Report the
      // mismatch through `fail` so the server opens a durable review with a
      // null slot; nothing was stored, so no slot is claimed.
      const bool stored=backend.queueEnrollmentFailure(state.requestId,failure);
      Serial.printf("AS608 slot bitmap disagrees with the server mapping list; enrollment stopped before any write. Server failure report %s.\n",stored?"saved":"not saved");
      display.displayShowMessage("CAPTEUR A VERIFIER","VOIR DIRECTION",LCD_ERROR);
      hardware.buzzerError();hardware.setLeds(false,true);
      lastEventAt=millis();return;
    }
    const bool stored=backend.queueEnrollmentFailure(state.requestId,failure);
    Serial.printf("AS608 enrollment ended: %s; server failure report %s. No template was deleted.\n",enrollmentResultLabel(result),stored?"saved":"not saved");
    if(result==FingerprintEnrollmentResult::SAME_FINGER_NOT_RECOGNIZED){
      Serial.println("The existing enrolled finger was not recognized. Retry this same finger; no new template was stored.");
      display.displayShowMessage("DOIGT NON RECONNU",stored?"REESSAYEZ MEME DOIGT":"NVS A VERIFIER",LCD_ERROR);
    }else{
      display.displayShowMessage("INSCRIPTION ECHEC",stored?failure:"NVS A VERIFIER",LCD_ERROR);
    }
    hardware.buzzerError();hardware.setLeds(false,true);
  }
  lastEventAt=millis();
  return;
#else // Explicit MOCK-only fixture enrollment. Production uses the server-claimed path above.
  if(!pending.pending){Serial.println("No pending authorized enrollment request.");display.displayShowMessage("AUCUNE DEMANDE","INSCRIPTION REFUSEE",LCD_ERROR);hardware.buzzerError();return;}
  if(!fingerprint.ready()){display.displayShowMessage("CAPTEUR ABSENT","INSCRIPTION STOP",LCD_ERROR);return;}
  Serial.printf("TEST enrollment for %s; capture one finger twice; slot %u.\n",pending.displayName,pending.templateId);
  enrollmentActive=true;const bool ok=fingerprint.enrollStudent(pending.templateId,showEnrollProgress);enrollmentActive=false;
  if(ok){display.displayShowMessage("INSCRIPTION OK",pending.displayName,LCD_SUCCESS);hardware.buzzerEnrollmentSuccess();hardware.setLeds(true,false);backend.clearEnrollment();pending={false,0,nullptr,nullptr};}
  else{display.displayShowMessage("INSCRIPTION ECHEC","EMPLACEMENT GARDE",LCD_ERROR);hardware.buzzerError();hardware.setLeds(false,true);}
  lastEventAt=millis();
#endif
}

static void handleCommand(const char *cmd){
  lastEventAt=millis();
  if(handleQueueCommand(cmd)) return;
  if(!strcmp(cmd,"QUEUE HELP")){
    Serial.println("QUEUE LIST | QUEUE ARCHIVE <uuid> | QUEUE RESTORE <uuid> | QUEUE EXPORT <uuid> | QUEUE RELEASE <uuid> | CONFIRM RELEASE <uuid>");
    return;
  }
  if(!strcmp(cmd,"HELP")){Serial.println("Commands: HELP, STATUS, INFO, LIST, RETRY, SETCLOCK, ENROLL SAMPLE A|SAMPLE B (MOCK ONLY), CANCEL, SCHEDULE, DELETE <1-127>, CONFIRM DELETE <1-127>, RECOVER <event_uuid>, CONFIRM RECOVER <event_uuid>");return;}
  if(!strcmp(cmd,"INFO")){fingerprint.printInfo(Serial);Serial.printf("Backend=%s; WiFi=%s; pending=%u; quarantined=%u\n",backend.modeLabelFrench(),network.statusFrench(),backend.pendingCount(),backend.quarantinedCount());return;}
  if(!strcmp(cmd,"LIST")){
    uint8_t occupiedBitmap[16]={};
    if(!fingerprint.readOccupiedSlotBitmap(occupiedBitmap)){
      Serial.println("AS608 occupancy lookup failed; the sensor was not treated as empty.");return;
    }
#if BACKEND_MODE_MOCK
    Serial.println("MOCK MODE: server mapping status is unavailable.");
    for(uint8_t slot=1;slot<=127;++slot){
      if(occupiedBitmap[slot/8]&(1U<<(slot%8)))Serial.printf("SLOT %u: SENSOR OCCUPIED; SERVER MAPPING UNKNOWN\n",slot);
    }
#else
    if(!backend.refreshMappedTemplateSlots()){
      Serial.println("Server mapping lookup failed; no occupied sensor slot is marked unmapped.");
      for(uint8_t slot=1;slot<=127;++slot){
        if(occupiedBitmap[slot/8]&(1U<<(slot%8)))Serial.printf("SLOT %u: SENSOR OCCUPIED; SERVER MAPPING UNKNOWN\n",slot);
      }
      return;
    }
    bool hasOccupiedSlots=false,hasServerMappings=false;
    for(uint8_t slot=1;slot<=127;++slot){
      const bool sensorOccupied=(occupiedBitmap[slot/8]&(1U<<(slot%8)))!=0;
      const bool serverMapped=backend.isTemplateMapped(slot);
      if(sensorOccupied){
        hasOccupiedSlots=true;
        Serial.printf("SLOT %u: SENSOR OCCUPIED; SERVER %s\n",slot,serverMapped?"MAPPED":"UNMAPPED");
      }else if(serverMapped){
        Serial.printf("SLOT %u: SERVER MAPPED; SENSOR EMPTY\n",slot);
      }
      if(serverMapped)hasServerMappings=true;
    }
    if(!hasOccupiedSlots)Serial.println("No occupied sensor slots.");
    if(!hasServerMappings)Serial.println("No active server mappings reported for this device.");
    bool mismatch=false;
    if(!backend.reconcileTemplateSlots(occupiedBitmap,mismatch)){
      Serial.println("RECONCILIATION: server mapping list unavailable; sensor status unknown.");
    }else if(mismatch){
      Serial.println("RECONCILIATION: sensor and server disagree. Enrollment will refuse to write until this is resolved.");
    }else{
      Serial.println("RECONCILIATION: sensor occupancy matches the server mapping list.");
    }
#endif
    return;
  }
  if(!strcmp(cmd,"RETRY")){Serial.println("Retry requested. The next eligible sync cycle is requested now; backend retry intervals remain in effect.");lastEventAt=millis()-6501UL;return;}
  if(!strcmp(cmd,"SETCLOCK")){if(rtc.synchronizeFromBuildTime()){display.displayShowMessage("HORLOGE REGLEE","HEURE LOCALE PC",LCD_SUCCESS);}else{Serial.println("Reglage impossible: DS3231 absent ou horodatage de build invalide.");display.displayShowMessage("ERREUR HORLOGE","VERIFIEZ DS3231",LCD_ERROR);}return;}
  if(!strcmp(cmd,"STATUS")){printSystemStatus(display,fingerprint,rtc,attendance,hardware);Serial.printf("WiFi: %s; backend: %s; pending: %u; quarantined: %u; UTC ready: %s\n",network.statusFrench(),backend.modeLabelFrench(),backend.pendingCount(),backend.quarantinedCount(),rtc.utcNow()?"YES":"NO");return;}
  if(!strcmp(cmd,"SCHEDULE")){showIdle();return;}
  if(!strcmp(cmd,"CANCEL")){backend.clearEnrollment();pending={false,0,nullptr,nullptr};Serial.println("Enrollment request cancelled.");display.displayShowMessage("DEMANDE ANNULEE","MODE TEST",LCD_MESSAGE);return;}
  if(!strncmp(cmd,"ENROLL ",7)){if(backend.selectMockEnrollment(cmd+7)){pending=backend.pendingEnrollment();Serial.printf("TEST enrollment selected: %s, sensor ID %u. Press GPIO32.\n",pending.displayName,pending.templateId);display.displayShowMessage("DEMANDE TEST",pending.displayName,LCD_MESSAGE);}else{Serial.println("Selection refused. Use ENROLL SAMPLE A or ENROLL SAMPLE B in MOCK mode.");display.displayShowMessage("DEMANDE REFUSEE","VOIR SITE WEB",LCD_ERROR);}return;}
  unsigned id=0;char extra=0;
  if(sscanf(cmd,"DELETE %u %c",&id,&extra)==1&&id>=1&&id<=127){
#if BACKEND_MODE_MOCK
    armedDeleteId=(uint8_t)id;deleteArmedAt=millis();Serial.printf("MOCK deletion armed for sensor slot %u; confirm exact command within 15 seconds.\n",id);display.displayShowMessage("SUPPRIMER ?", "CONFIRMEZ CONSOLE",LCD_MESSAGE);
#else
    Serial.println("Deletion is disabled in production because the device cannot verify the server mapping for this sensor slot. Template retained.");display.displayShowMessage("SUPPRESSION BLOQUEE","VOIR DIRECTION",LCD_ERROR);
#endif
    return;
  }
  if(sscanf(cmd,"CONFIRM DELETE %u %c",&id,&extra)==1&&id>=1&&id<=127){
#if BACKEND_MODE_MOCK
    if(armedDeleteId==id&&deleteArmedAt&&millis()-deleteArmedAt<=15000){armedDeleteId=0;deleteArmedAt=0;uint8_t result=fingerprint.deleteTemplate((uint8_t)id);bool ok=result==FINGERPRINT_OK;Serial.printf("Slot %u deletion %s; code=%u\n",id,ok?"confirmed":"failed",result);display.displayShowMessage(ok?"MODELE SUPPRIME":"SUPPRESSION ECHEC",ok?"ID CAPTEUR":"VOIR CONSOLE",ok?LCD_SUCCESS:LCD_ERROR);return;}
#else
    armedDeleteId=0;deleteArmedAt=0;Serial.println("Deletion is disabled in production because the device cannot verify the server mapping for this sensor slot. Template retained.");display.displayShowMessage("SUPPRESSION BLOQUEE","VOIR DIRECTION",LCD_ERROR);return;
#endif
  }
  if(!strncmp(cmd,"RECOVER ",8)&&strlen(cmd+8)==36){snprintf(armedRecoveryEvent,sizeof(armedRecoveryEvent),"%s",cmd+8);recoveryArmedAt=millis();Serial.println("Quarantined event recovery armed; confirm exact event UUID within 15 seconds.");display.displayShowMessage("RECUPERER ?","CONFIRMEZ CONSOLE",LCD_MESSAGE);return;}
  if(!strncmp(cmd,"CONFIRM RECOVER ",16)&&strlen(cmd+16)==36&&recoveryArmedAt&&millis()-recoveryArmedAt<=15000&&!strcmp(armedRecoveryEvent,cmd+16)){const bool ok=backend.recoverQuarantined(cmd+16);armedRecoveryEvent[0]='\0';recoveryArmedAt=0;Serial.printf("Quarantined event recovery %s.\n",ok?"confirmed":"failed");display.displayShowMessage(ok?"EVENEMENT REACTIVE":"RECUPERATION ECHEC",ok?"SYNC EN ATTENTE":"VOIR CONSOLE",ok?LCD_SUCCESS:LCD_ERROR);return;}
  if(!strncmp(cmd,"CONFIRM DELETE",14)){armedDeleteId=0;deleteArmedAt=0;Serial.println("Deletion confirmation invalid or expired; template retained.");display.displayShowMessage("CONFIRMATION","INVALIDE",LCD_ERROR);return;}
  Serial.println("Unknown command. Type HELP.");
}

void setup(){
  Serial.begin(SERIAL_BAUD);delay(300);hardware.begin();
  Serial.println("====================================\nSMART SCHOOL TEST\n====================================");
  display.begin();rtc.begin();fingerprint.begin();network.begin();backend.begin(network.connected());schedule.begin();attendance.begin(backend);
#if BACKEND_MODE_MOCK
  if(!rtc.ready())display.displayShowMessage("HORLOGE A REGLER","PRESENCE BLOQUEE",LCD_ERROR);
#else
  const DeviceEnrollmentState enrollmentState=backend.deviceEnrollmentState();
  if(!rtc.utcNow())display.displayShowMessage("HORLOGE: SYNC...","CONNEXION REQUISE",LCD_MESSAGE);
  else if(enrollmentState.phase==DeviceEnrollmentPhase::CLAIMED)display.displayShowMessage("INSCRIPTION PRETE","APPUYEZ BOUTON",LCD_MESSAGE);
  else if(enrollmentState.phase==DeviceEnrollmentPhase::SENSOR_ACTIVE)display.displayShowMessage("CAPTEUR A VERIFIER","VOIR DIRECTION",LCD_ERROR);
  else if(enrollmentState.phase==DeviceEnrollmentPhase::COMPLETE_PENDING)display.displayShowMessage("INSCRIPTION EN ATT.","SYNC SERVEUR...",LCD_MESSAGE);
  else if(enrollmentState.phase==DeviceEnrollmentPhase::FAILURE_PENDING)display.displayShowMessage("ECHEC EN ATTENTE","SYNC SERVEUR...",LCD_MESSAGE);
  else if(enrollmentState.phase==DeviceEnrollmentPhase::REVIEW_REQUIRED)display.displayShowMessage("VOIR DIRECTION","EMPLACEMENT GARDE",LCD_ERROR);
  else if(enrollmentState.phase==DeviceEnrollmentPhase::STORAGE_BLOCKED)display.displayShowMessage("NVS INSCRIPTION","VOIR CONSOLE",LCD_ERROR);
  else if(fingerprint.ready())showIdle();
  else display.displayShowMessage("CAPTEUR ABSENT","VOIR CONSOLE",LCD_ERROR);
#endif
#if BACKEND_MODE_MOCK
  else if(fingerprint.ready())showIdle();
  else display.displayShowMessage("CAPTEUR ABSENT","VOIR CONSOLE",LCD_ERROR);
#endif
  Serial.printf("Backend: %s. HELP pour commandes.\n",backend.modeLabelFrench());
}

void loop(){
  char command[64];while(commandReader.readLine(command,sizeof(command)))handleCommand(command);
  hardware.updateButtons();
  if(hardware.takeEnrollPress()){infoPage=0;beginEnrollment();}
  if(hardware.takeReservedPress()&&!enrollmentActive){
    infoPage=(infoPage+1)%3;
    if(infoPage==1){char r2[24];snprintf(r2,sizeof(r2),"%s",network.statusFrench());display.displayShowMessage("WIFI",r2,LCD_MESSAGE);lastEventAt=millis();}
    else if(infoPage==2){char r2[24];snprintf(r2,sizeof(r2),"%u EN ATTENTE",(unsigned)backend.pendingCount());display.displayShowMessage("HORS LIGNE",r2,LCD_MESSAGE);lastEventAt=millis();}
    else{showIdle();}
  }
  hardware.updateBuzzer();network.update();display.update();
  if(!enrollmentActive&&!scanLatched&&millis()-lastEventAt>6500){
    backend.synchronizeClock(rtc);
    uint8_t enrolledTemplateId=0;
    const DeviceEnrollmentState beforeSync=backend.deviceEnrollmentState();
    const EnrollmentSyncEvent enrollmentEvent=backend.syncEnrollment(enrolledTemplateId);
    if(enrollmentEvent==EnrollmentSyncEvent::REQUEST_CLAIMED){
      const DeviceEnrollmentState state=backend.deviceEnrollmentState();
      Serial.printf("Direction enrollment request %s claimed. Press GPIO32 to begin local AS608 capture.\n",state.requestId);
      display.displayShowMessage("INSCRIPTION PRETE","APPUYEZ BOUTON",LCD_MESSAGE);
      hardware.setLeds(false,false);lastEventAt=millis();
    }else if(enrollmentEvent==EnrollmentSyncEvent::ENROLLED){
      Serial.printf("Server confirmed enrollment for sensor template %u.\n",enrolledTemplateId);
      display.displayShowMessage("INSCRIPTION VALIDEE","SERVEUR CONFIRME",LCD_SUCCESS);
      hardware.buzzerEnrollmentSuccess();finishFeedback(true);
    }else if(enrollmentEvent==EnrollmentSyncEvent::MAX_TEMPLATES_REFUSED){
      const EnrollmentMaxTemplatesNotice cap=backend.enrollmentMaxTemplatesNotice();
      char lcd[18];
      if(cap.templateLimit>=1&&cap.templateLimit<=5)snprintf(lcd,sizeof(lcd),"MAX TEMPLATES %u/%u",(unsigned)cap.templateCount,(unsigned)cap.templateLimit);
      else snprintf(lcd,sizeof(lcd),"MAX TEMPLATES");
      Serial.printf("Direction enrollment refused on claim: %u/%u templates already active. No sixth template can be enrolled; closing request as MAX_TEMPLATES_REACHED.\n",(unsigned)cap.templateCount,(unsigned)cap.templateLimit);
      display.displayShowMessage(lcd,"AUCUN 6E GABARIT",LCD_REJECTED);
      hardware.buzzerError();finishFeedback(false);
    }else if(enrollmentEvent==EnrollmentSyncEvent::FAILED){
      const EnrollmentMaxTemplatesNotice cap=backend.enrollmentMaxTemplatesNotice();
      const bool capRefusal=cap.templateLimit>=1&&cap.templateLimit<=5;
      const bool capFailureCode=!strcmp(beforeSync.failureCode,"MAX_TEMPLATES_REACHED");
      if(capRefusal||capFailureCode){
        // The server acknowledged the explicit refusal. Keep the same message
        // the operator already saw instead of a generic failure screen. The
        // count/limit only exist when the receipt in this boot carried them;
        // after a reboot the message stays explicit without inventing numbers.
        char lcd[18];
        if(capRefusal)snprintf(lcd,sizeof(lcd),"MAX TEMPLATES %u/%u",(unsigned)cap.templateCount,(unsigned)cap.templateLimit);
        else snprintf(lcd,sizeof(lcd),"MAX TEMPLATES");
        if(capRefusal)Serial.printf("Server confirmed the refusal: %u/%u templates. The sixth template stays impossible until Direction changes the pilot limit.\n",
          (unsigned)cap.templateCount,(unsigned)cap.templateLimit);
        else Serial.println("Server confirmed the explicit template-limit refusal. Count and limit were not carried across the reboot; the next server check will report them. No sixth template is possible.");
        display.displayShowMessage(lcd,"AUCUN 6E GABARIT",LCD_REJECTED);
        backend.setEnrollmentMaxTemplatesNotice(0,0,0);
      }else{
        Serial.println("Server confirmed the sensor enrollment failure report.");
        display.displayShowMessage("INSCRIPTION REFUSEE","VOIR DIRECTION",LCD_REJECTED);
      }
      hardware.buzzerError();finishFeedback(false);
    }else if(enrollmentEvent==EnrollmentSyncEvent::REVIEW_RESOLVED){
      Serial.println("Direction resolved the enrollment review; terminal is free to claim new work.");
      display.displayShowMessage("REVUE CLOTUREE","NOUVELLE DEMANDE",LCD_SUCCESS);
      hardware.setLeds(false,false);lastEventAt=millis();
    }else if(enrollmentEvent==EnrollmentSyncEvent::REVIEW_REQUIRED){
      const DeviceEnrollmentState state=backend.deviceEnrollmentState();
      if(state.phase==DeviceEnrollmentPhase::FAILURE_PENDING&& (!strcmp(state.failureCode,"TEMPLATE_STATE_UNCERTAIN")||!strcmp(state.failureCode,"SLOT_MAPPING_MISMATCH"))){
        Serial.printf("Enrollment request %s was interrupted during sensor work. Slot is unknown; do not retry or delete until the AS608 is checked.\n",state.requestId);
      }else{
        Serial.printf("Enrollment request %s needs Direction review. Sensor template %u remains stored; do not retry or delete it.\n",state.requestId,state.templateId);
      }
      display.displayShowMessage("VOIR DIRECTION","EMPLACEMENT GARDE",LCD_ERROR);
      hardware.buzzerError();finishFeedback(false);
    }
    AttendanceReply synced{};
    if(enrollmentEvent==EnrollmentSyncEvent::NONE&&backend.syncPending(synced)){
      const bool accepted=synced.result==AttendanceResult::CONFIRMED||synced.result==AttendanceResult::DUPLICATE;
      const bool review=synced.result==AttendanceResult::REVIEW_REQUIRED || synced.accessReview;
      display.displayShowMessage(review?"SYNC A VALIDER":accepted?"SYNC CONFIRMEE":"SYNC REFUSEE",
        review?"VOIR DIRECTION":accepted?"PRESENCE EN LIGNE":"VOIR DIRECTION",
        review?LCD_MESSAGE:accepted?LCD_SUCCESS:LCD_REJECTED);
      if(review)hardware.buzzerPreviousAbsence();else if(accepted)hardware.buzzerSuccess();else hardware.buzzerUnauthorized();
      finishFeedback(accepted&&!review);
    }
  }
  if(armedDeleteId&&millis()-deleteArmedAt>15000){armedDeleteId=0;deleteArmedAt=0;Serial.println("Deletion request expired; template retained.");}
  if(recoveryArmedAt&&millis()-recoveryArmedAt>15000){armedRecoveryEvent[0]='\0';recoveryArmedAt=0;Serial.println("Quarantined event recovery expired; event retained.");}
  if(millis()-lastEventAt>3000&&display.state()!=LCD_IDLE&& !enrollmentActive){infoPage=0;hardware.setLeds(false,false);showIdle();}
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
