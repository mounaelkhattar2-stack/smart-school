#include "fingerprint_manager.h"

static const char *sensorCodeName(uint8_t c){switch(c){case FINGERPRINT_OK:return "OK";case FINGERPRINT_NOFINGER:return "NO_FINGER";case FINGERPRINT_PACKETRECIEVEERR:return "COMMUNICATION_ERROR";case FINGERPRINT_IMAGEFAIL:return "IMAGE_CAPTURE_ERROR";case FINGERPRINT_IMAGEMESS:return "IMAGE_TOO_MESSY";case FINGERPRINT_FEATUREFAIL:return "FEATURE_EXTRACTION_FAILED";case FINGERPRINT_INVALIDIMAGE:return "INVALID_IMAGE";case FINGERPRINT_NOTFOUND:return "NO_MATCH";case FINGERPRINT_ENROLLMISMATCH:return "FINGER_MISMATCH";case FINGERPRINT_BADLOCATION:return "INVALID_OR_EMPTY_SLOT";case FINGERPRINT_FLASHERR:return "SENSOR_FLASH_ERROR";case FINGERPRINT_TIMEOUT:return "PACKET_TIMEOUT";case FINGERPRINT_BADPACKET:return "MALFORMED_PACKET";default:return "UNRECOGNIZED_MODULE_STATUS";}}
static void logCode(const char *op,uint8_t c){Serial.printf("AS608 %s status=%u/0x%02X (%s)\n",op,c,c,sensorCodeName(c));}
bool FingerprintManager::connectAt(uint32_t baud){serial_.begin(baud,SERIAL_8N1,FINGER_RX_PIN,FINGER_TX_PIN);finger_.begin(baud);delay(100);bool ok=finger_.verifyPassword();Serial.printf("AS608 verify @%lu: %s\n",(unsigned long)baud,ok?"OK":"FAIL");return ok;}
void FingerprintManager::begin(){ready_=connectAt(FINGER_BAUD_PRIMARY);if(!ready_){Serial.println("AS608 retry at 9600");ready_=connectAt(FINGER_BAUD_FALLBACK);}if(ready_){uint8_t c=finger_.getParameters();logCode("getParameters",c);if(c==FINGERPRINT_OK)Serial.printf("capacity=%u security=%u packet=%u baud=%u\n",finger_.capacity,finger_.security_level,finger_.packet_len,finger_.baud_rate);templateCount();}}
uint16_t FingerprintManager::templateCount(){if(!ready_)return 0;uint8_t c=finger_.getTemplateCount();logCode("getTemplateCount",c);return c==FINGERPRINT_OK?finger_.templateCount:0;}
void FingerprintManager::printInfo(Print &out){
  if(!ready_){out.println("AS608: NOT READY");return;}
  const uint8_t c=finger_.getParameters();
  if(c!=FINGERPRINT_OK){out.printf("AS608 parameters unavailable; code=%u\n",c);return;}
  out.printf("AS608 capacity=%u security=%u packet=%u baud=%u\n",finger_.capacity,
    finger_.security_level,finger_.packet_len,finger_.baud_rate);
  out.printf("AS608 templates=%u\n",templateCount());
}
bool FingerprintManager::readOccupiedSlotBitmap(uint8_t out[16]){
  if(!ready_||!out)return false;
  uint8_t sensorBitmap[32];
  if(!readTemplateIndexPage(0,sensorBitmap))return false;
  memcpy(out,sensorBitmap,16);
  return true;
}
bool FingerprintManager::listOccupiedSlots(Print &out,uint8_t first,uint8_t last){
  if(!ready_||first<1||last<first||last>127)return false;
  uint8_t bitmap[32];
  if(!readTemplateIndexPage(0,bitmap))return false;
  uint8_t count=0;
  for(uint8_t slot=first;slot<=last;++slot){
    if((bitmap[slot/8]&(1U<<(slot%8)))!=0){out.printf("SLOT %u OCCUPIED; mapping is server-authoritative\n",slot);++count;}
  }
  out.printf("Occupied slots in range %u-%u: %u\n",first,last,count);
  return true;
}
uint8_t FingerprintManager::scan(){if(!ready_)return FINGERPRINT_PACKETRECIEVEERR;lastCode_=finger_.getImage();if(lastCode_!=FINGERPRINT_OK&&lastCode_!=FINGERPRINT_NOFINGER&&millis()-lastImageErrorAt_>=2000){logCode("getImage",lastCode_);lastImageErrorAt_=millis();}return lastCode_;}
uint8_t FingerprintManager::convertAndSearch(){lastCode_=finger_.image2Tz(1);logCode("image2Tz recognition",lastCode_);if(lastCode_!=FINGERPRINT_OK)return lastCode_;lastCode_=finger_.fingerFastSearch();if(lastCode_==FINGERPRINT_OK||lastCode_==FINGERPRINT_NOTFOUND||millis()-lastSearchErrorAt_>=2000){logCode("fingerFastSearch",lastCode_);if(lastCode_!=FINGERPRINT_OK&&lastCode_!=FINGERPRINT_NOTFOUND)lastSearchErrorAt_=millis();}return lastCode_;}
bool FingerprintManager::waitForImage(uint32_t timeout){uint32_t start=millis();while(millis()-start<timeout){if(scan()==FINGERPRINT_OK)return true;delay(50);}return false;}
bool FingerprintManager::waitForRemoval(uint32_t timeout){uint32_t start=millis();while(millis()-start<timeout){if(scan()==FINGERPRINT_NOFINGER)return true;delay(70);}return false;}

bool FingerprintManager::readTemplateIndexPage(uint8_t page,uint8_t bitmap[32]){
  if(!ready_||!bitmap||page>3)return false;
  uint8_t command[]={0x1F,page};
  Adafruit_Fingerprint_Packet request(FINGERPRINT_COMMANDPACKET,sizeof(command),command);
  finger_.writeStructuredPacket(request);
  uint8_t responseSeed=0;
  Adafruit_Fingerprint_Packet response(FINGERPRINT_ACKPACKET,0,&responseSeed);
  uint8_t rc=finger_.getStructuredPacket(&response,1500);
  if(rc!=FINGERPRINT_OK){Serial.printf("AS608 ReadIndexTable page=%u transport error=%u\n",page,rc);return false;}
  if(response.type!=FINGERPRINT_ACKPACKET||response.length!=35){
    Serial.printf("AS608 ReadIndexTable page=%u invalid type=%u length=%u\n",page,response.type,response.length);
    return false;
  }
  if(response.data[0]!=FINGERPRINT_OK){Serial.printf("AS608 ReadIndexTable page=%u rejected ack=%u\n",page,response.data[0]);return false;}
  uint16_t checksum=(uint16_t)response.type+(uint8_t)(response.length>>8)+(uint8_t)response.length;
  for(uint8_t i=0;i<33;++i)checksum+=response.data[i];
  const uint16_t received=((uint16_t)response.data[33]<<8)|response.data[34];
  if(checksum!=received){Serial.printf("AS608 ReadIndexTable checksum error page=%u\n",page);return false;}
  memcpy(bitmap,&response.data[1],32);
  return true;
}

bool FingerprintManager::templateSlotOccupied(uint16_t id,bool &occupied){
  if(id>1023)return false;
  uint8_t bitmap[32];
  const uint8_t page=(uint8_t)(id/256);
  const uint8_t pageOffset=(uint8_t)(id%256);
  if(!readTemplateIndexPage(page,bitmap))return false;
  occupied=(bitmap[pageOffset/8]&(1U<<(pageOffset%8)))!=0;
  return true;
}

static FingerprintEnrollmentResult enrollmentCaptureError(uint8_t code){
  if(code==FINGERPRINT_PACKETRECIEVEERR||code==FINGERPRINT_TIMEOUT||code==FINGERPRINT_BADPACKET)return FingerprintEnrollmentResult::SENSOR_COMMUNICATION_ERROR;
  if(code==FINGERPRINT_IMAGEFAIL||code==FINGERPRINT_IMAGEMESS||code==FINGERPRINT_FEATUREFAIL||code==FINGERPRINT_INVALIDIMAGE)return FingerprintEnrollmentResult::INVALID_CAPTURE;
  return FingerprintEnrollmentResult::CAPTURE_TIMEOUT;
}

bool FingerprintManager::enrollStudent(uint8_t slot,FingerprintProgressCallback cb){
  if(slot<1||slot>2)return false;
  return enrollAtSlot(slot,0,cb,nullptr)==FingerprintEnrollmentResult::SUCCESS;
}

bool FingerprintManager::lastEnrollmentSlotOccupied(uint8_t &occupiedSlot){
  occupiedSlot=0;
  if(!ready_||chosenSlot_<1||chosenSlot_>127)return false;
  bool occupied=false;
  if(!templateSlotOccupied(chosenSlot_,occupied)||!occupied)return false;
  occupiedSlot=chosenSlot_;
  return true;
}

FingerprintEnrollmentResult FingerprintManager::enrollFirstAvailable(uint8_t &templateId,uint8_t existingTemplateCount,FingerprintProgressCallback cb,FingerprintDuplicateCheck duplicateCheck,FingerprintSlotCheck slotCheck){
  templateId=0;
  maxTemplatesMatchedSlot_=0;
  maxTemplatesCount_=0;
  maxTemplatesLimit_=0;
  if(!ready_)return FingerprintEnrollmentResult::SENSOR_NOT_READY;
  if(existingTemplateCount>4){
    // Even before opening the sensor, the server-authorized maximum is already
    // reached. No capture is requested and nothing can be written.
    maxTemplatesCount_=existingTemplateCount;
    Serial.printf("AS608 enrollment refused before capture: template count %u already at the authorized maximum; no sixth template can be enrolled.\n",existingTemplateCount);
    return FingerprintEnrollmentResult::MAX_TEMPLATES_REACHED;
  }
  if(!finger_.verifyPassword()){Serial.println("AS608 enrollment handshake failed; no template written.");return FingerprintEnrollmentResult::SENSOR_AUTH_FAILED;}

  if(cb)cb(FingerprintProgress::CHECKING_SLOT,0);
  uint8_t bitmap[32];
  if(!readTemplateIndexPage(0,bitmap))return FingerprintEnrollmentResult::INDEX_READ_FAILED;
  // Reconcile the whole sensor picture with the server's mapping list before
  // choosing a slot. A mismatch means either an orphan template already exists
  // or the server believes in a template the sensor does not hold; in both
  // cases writing here would waste a slot or orphan another one.
  if(slotCheck){
    const SlotCheckVerdict verdict=slotCheck(bitmap);
    if(verdict==SlotCheckVerdict::MISMATCH)return FingerprintEnrollmentResult::SLOT_MAPPING_MISMATCH;
    if(verdict!=SlotCheckVerdict::OK)return FingerprintEnrollmentResult::SLOT_CHECK_UNAVAILABLE;
  }
  uint8_t slot=0;
  const uint8_t maxSlot=finger_.capacity<127?static_cast<uint8_t>(finger_.capacity):127;
  for(uint8_t candidate=1;candidate<=maxSlot;++candidate){
    if((bitmap[candidate/8]&(1U<<(candidate%8)))==0){slot=candidate;break;}
  }
  if(slot==0)return FingerprintEnrollmentResult::NO_FREE_SLOT;
  chosenSlot_=slot;
  const FingerprintEnrollmentResult result=enrollAtSlot(slot,existingTemplateCount,cb,duplicateCheck);
  if(result==FingerprintEnrollmentResult::SUCCESS)templateId=slot;
  return result;
}

FingerprintEnrollmentResult FingerprintManager::enrollAtSlot(uint8_t slot,uint8_t existingTemplateCount,FingerprintProgressCallback cb,FingerprintDuplicateCheck duplicateCheck){
  if(!ready_)return FingerprintEnrollmentResult::SENSOR_NOT_READY;
  if(!finger_.verifyPassword())return FingerprintEnrollmentResult::SENSOR_AUTH_FAILED;
  bool occupied=false;
  if(!templateSlotOccupied(slot,occupied)||occupied)return FingerprintEnrollmentResult::INDEX_READ_FAILED;

  uint8_t c=finger_.getTemplateCount();logCode("pre-enrollment count",c);
  if(c!=FINGERPRINT_OK)return FingerprintEnrollmentResult::SENSOR_COMMUNICATION_ERROR;
  const uint16_t initialCount=finger_.templateCount;

  if(cb)cb(FingerprintProgress::FIRST_CAPTURE,slot);
  if(!waitForImage(FINGER_WAIT_MS))return enrollmentCaptureError(lastCode_);
  c=finger_.image2Tz(1);logCode("capture 1 image2Tz",c);
  if(c!=FINGERPRINT_OK)return enrollmentCaptureError(c);

  if(cb)cb(FingerprintProgress::CHECKING_DUPLICATE,slot);
  c=finger_.fingerFastSearch();logCode("enrollment duplicate search",c);
  if(c==FINGERPRINT_OK){
    const uint16_t matchedId=finger_.fingerID;
    if(matchedId<1||matchedId>127||!duplicateCheck)
      return FingerprintEnrollmentResult::FINGER_ALREADY_REGISTERED;
    uint8_t serverCount=0,serverLimit=0;
    const DuplicateVerdict verdict=duplicateCheck(static_cast<uint8_t>(matchedId),serverCount,serverLimit);
    if(verdict==DuplicateVerdict::MAX_TEMPLATES){
      // The same student's finger matched an existing slot, so this is not a
      // foreign template: the server is refusing a sixth template. Remember the
      // matched slot and stop before any write, so nothing is overwritten.
      maxTemplatesMatchedSlot_=static_cast<uint8_t>(matchedId);
      maxTemplatesCount_=serverCount;
      maxTemplatesLimit_=serverLimit;
      Serial.printf("AS608 match in slot %u is this student's own finger, but the server reports the authorized maximum is already reached; no sixth template will be written.\n",matchedId);
      return FingerprintEnrollmentResult::MAX_TEMPLATES_REACHED;
    }
    if(verdict!=DuplicateVerdict::AUTHORIZED)
      return FingerprintEnrollmentResult::FINGER_ALREADY_REGISTERED;
    Serial.printf("AS608 match in slot %u was authorized by the server for this student's next template.\n",matchedId);
  }else if(c==FINGERPRINT_NOTFOUND){
    // Once a student's first template is mapped, every later enrollment must
    // first match that student's existing finger. A sensor non-match can be a
    // false rejection, so ask the operator to retry instead of enrolling a
    // different finger under the same stable student ID.
    if(existingTemplateCount>0)return FingerprintEnrollmentResult::SAME_FINGER_NOT_RECOGNIZED;
  }else{
    if(c==FINGERPRINT_PACKETRECIEVEERR||c==FINGERPRINT_TIMEOUT||c==FINGERPRINT_BADPACKET)return FingerprintEnrollmentResult::SENSOR_COMMUNICATION_ERROR;
    return FingerprintEnrollmentResult::FINGERPRINT_SEARCH_FAILED;
  }

  if(cb)cb(FingerprintProgress::REMOVE_FOR_SECOND,slot);
  if(!waitForRemoval(FINGER_REMOVE_WAIT_MS))return enrollmentCaptureError(lastCode_);
  if(cb)cb(FingerprintProgress::SECOND_CAPTURE,slot);
  if(!waitForImage(FINGER_WAIT_MS))return enrollmentCaptureError(lastCode_);
  c=finger_.image2Tz(2);logCode("capture 2 image2Tz",c);
  if(c!=FINGERPRINT_OK)return enrollmentCaptureError(c);
  c=finger_.createModel();logCode("createModel",c);
  if(c==FINGERPRINT_ENROLLMISMATCH)return FingerprintEnrollmentResult::FINGER_MISMATCH;
  if(c!=FINGERPRINT_OK)return enrollmentCaptureError(c);

  if(cb)cb(FingerprintProgress::SAVING_TEMPLATE,slot);
  c=finger_.storeModel(slot);logCode("storeModel",c);
  if(c!=FINGERPRINT_OK)return FingerprintEnrollmentResult::STORE_FAILED;
  if(cb)cb(FingerprintProgress::VERIFYING_TEMPLATE,slot);
  c=finger_.loadModel(slot);logCode("verify stored template",c);
  if(c!=FINGERPRINT_OK)return FingerprintEnrollmentResult::VERIFICATION_FAILED;
  c=finger_.getTemplateCount();logCode("verify stored template count",c);
  if(c!=FINGERPRINT_OK||finger_.templateCount!=initialCount+1)return FingerprintEnrollmentResult::VERIFICATION_FAILED;
  if(!templateSlotOccupied(slot,occupied)||!occupied)return FingerprintEnrollmentResult::VERIFICATION_FAILED;

  if(cb)cb(FingerprintProgress::TEMPLATE_SAVED,slot);
  return FingerprintEnrollmentResult::SUCCESS;
}
uint8_t FingerprintManager::deleteTemplate(uint8_t id){if(!ready_||id<1||id>127)return FINGERPRINT_BADLOCATION;uint8_t c=finger_.deleteModel(id);logCode("deleteModel",c);return c;}
