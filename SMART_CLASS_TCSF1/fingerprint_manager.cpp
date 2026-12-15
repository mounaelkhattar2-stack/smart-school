#include "fingerprint_manager.h"

static const char *sensorCodeName(uint8_t c){switch(c){case FINGERPRINT_OK:return "OK";case FINGERPRINT_NOFINGER:return "NO_FINGER";case FINGERPRINT_PACKETRECIEVEERR:return "COMMUNICATION_ERROR";case FINGERPRINT_IMAGEFAIL:return "IMAGE_CAPTURE_ERROR";case FINGERPRINT_IMAGEMESS:return "IMAGE_TOO_MESSY";case FINGERPRINT_FEATUREFAIL:return "FEATURE_EXTRACTION_FAILED";case FINGERPRINT_INVALIDIMAGE:return "INVALID_IMAGE";case FINGERPRINT_NOTFOUND:return "NO_MATCH";case FINGERPRINT_ENROLLMISMATCH:return "FINGER_MISMATCH";case FINGERPRINT_BADLOCATION:return "INVALID_OR_EMPTY_SLOT";case FINGERPRINT_FLASHERR:return "SENSOR_FLASH_ERROR";case FINGERPRINT_TIMEOUT:return "PACKET_TIMEOUT";case FINGERPRINT_BADPACKET:return "MALFORMED_PACKET";default:return "UNRECOGNIZED_MODULE_STATUS";}}
static void logCode(const char *op,uint8_t c){Serial.printf("AS608 %s status=%u/0x%02X (%s)\n",op,c,c,sensorCodeName(c));}
bool FingerprintManager::connectAt(uint32_t baud){serial_.begin(baud,SERIAL_8N1,FINGER_RX_PIN,FINGER_TX_PIN);finger_.begin(baud);delay(100);bool ok=finger_.verifyPassword();Serial.printf("AS608 verify @%lu: %s\n",(unsigned long)baud,ok?"OK":"FAIL");return ok;}
void FingerprintManager::begin(){ready_=connectAt(FINGER_BAUD_PRIMARY);if(!ready_){Serial.println("AS608 retry at 9600");ready_=connectAt(FINGER_BAUD_FALLBACK);}if(ready_){uint8_t c=finger_.getParameters();logCode("getParameters",c);if(c==FINGERPRINT_OK)Serial.printf("capacity=%u security=%u packet=%u baud=%u\n",finger_.capacity,finger_.security_level,finger_.packet_len,finger_.baud_rate);templateCount();}}
uint16_t FingerprintManager::templateCount(){if(!ready_)return 0;uint8_t c=finger_.getTemplateCount();logCode("getTemplateCount",c);return c==FINGERPRINT_OK?finger_.templateCount:0;}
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

bool FingerprintManager::enrollStudent(uint8_t slot,FingerprintProgressCallback cb){
  if(!ready_||slot<1||slot>2)return false;
  if(!finger_.verifyPassword()){Serial.println("AS608 enrollment handshake failed; no template written.");return false;}
  bool occupied=false;
  if(!templateSlotOccupied(slot,occupied)){Serial.printf("AS608 enrollment stopped: slot %u occupancy could not be verified.\n",slot);return false;}
  if(occupied){Serial.printf("Enrollment refused: template slot %u is occupied; no template overwritten.\n",slot);return false;}
  uint8_t c=finger_.getTemplateCount();logCode("pre-enrollment count",c);if(c!=FINGERPRINT_OK)return false;
  const uint16_t initialCount=finger_.templateCount;
  if(cb)cb(FingerprintProgress::FIRST_CAPTURE,slot);
  if(!waitForImage(FINGER_WAIT_MS))return false;
  c=finger_.image2Tz(1);logCode("capture 1 image2Tz",c);if(c!=FINGERPRINT_OK)return false;
  if(cb)cb(FingerprintProgress::REMOVE_FOR_SECOND,slot);
  if(!waitForRemoval(FINGER_REMOVE_WAIT_MS))return false;
  if(cb)cb(FingerprintProgress::SECOND_CAPTURE,slot);
  if(!waitForImage(FINGER_WAIT_MS))return false;
  c=finger_.image2Tz(2);logCode("capture 2 image2Tz",c);if(c!=FINGERPRINT_OK)return false;
  c=finger_.createModel();logCode("createModel",c);if(c!=FINGERPRINT_OK)return false;
  c=finger_.storeModel(slot);logCode("storeModel",c);if(c!=FINGERPRINT_OK)return false;
  c=finger_.loadModel(slot);logCode("verify stored template",c);if(c!=FINGERPRINT_OK)return false;
  c=finger_.getTemplateCount();logCode("verify stored template count",c);
  if(c!=FINGERPRINT_OK||finger_.templateCount!=initialCount+1)return false;
  if(!templateSlotOccupied(slot,occupied)||!occupied)return false;
  if(cb)cb(FingerprintProgress::TEMPLATE_SAVED,slot);
  return true;
}
uint8_t FingerprintManager::deleteTemplate(uint8_t id){if(!ready_||id<1||id>4)return FINGERPRINT_BADLOCATION;uint8_t c=finger_.deleteModel(id);logCode("deleteModel",c);return c;}
