#include "display_manager.h"
#include <Wire.h>
#include <string.h>

// Convert UTF-8 French accents to readable unaccented LCD characters.
static char lcdChar(const char *&p) {
  const uint8_t a = (uint8_t)*p++;
  if (a < 0x80) return (a >= 0x20 && a <= 0x7e) ? (char)a : '?';
  if (a == 0xc3 && *p) {
    const uint8_t b = (uint8_t)*p++;
    switch (b) {
      case 0x80: case 0x81: case 0x82: case 0x83: case 0x84: case 0xa0: case 0xa1: case 0xa2: case 0xa3: case 0xa4: return 'A';
      case 0x87: case 0xa7: return 'C';
      case 0x88: case 0x89: case 0x8a: case 0x8b: case 0xa8: case 0xa9: case 0xaa: case 0xab: return 'E';
      case 0x8c: case 0x8d: case 0x8e: case 0x8f: case 0xac: case 0xad: case 0xae: case 0xaf: return 'I';
      case 0x94: case 0x96: case 0xb4: case 0xb6: return 'O';
      case 0x99: case 0x9a: case 0x9b: case 0xb9: case 0xba: case 0xbb: return 'U';
      default: return '?';
    }
  }
  if (a == 0xc5 && *p == 0x93) { ++p; return 'O'; }
  return '?';
}

bool DisplayManager::begin() {
  if (ready_) return true;
  if (!wireStarted_) {
    wireStarted_ = Wire.begin(I2C_SDA_PIN, I2C_SCL_PIN);
    if (!wireStarted_) { Serial.println("I2C init error GPIO21/22"); return false; }
    Wire.setClock(I2C_CLOCK_HZ);
    Wire.setTimeOut(50);
  }
  for (uint8_t addr : I2C_LCD_CANDIDATES) {
    Wire.beginTransmission(addr);
    if (Wire.endTransmission() != 0) continue;
    address_ = addr; lcd_ = (addr == 0x27) ? &lcd27_ : &lcd3f_;
    lcd_->begin(LCD_COLUMNS, LCD_ROWS); lcd_->backlight(); ready_ = true;
    Serial.printf("LCD %ux%u I2C 0x%02X\n", LCD_COLUMNS, LCD_ROWS, address_);
    displayShowMessage("SMART SCHOOL", "DEMARRAGE...", LCD_STARTUP);
    return true;
  }
  Serial.println("LCD absent 0x27/0x3F; I2C scan suit."); scanBus(); return false;
}

void DisplayManager::scanBus() {
  uint8_t found=0;
  for (uint8_t a=1; a<127; ++a) { Wire.beginTransmission(a); if (!Wire.endTransmission()) { Serial.printf("I2C 0x%02X\n",a); ++found; } }
  if (!found) Serial.println("I2C: aucun peripherique");
}
void DisplayManager::displayClear() { if (!ready_) return; lcd_->begin(LCD_COLUMNS, LCD_ROWS); lcd_->backlight(); lcd_->clear(); memset(rows_,0,sizeof(rows_)); for(uint8_t r=0;r<LCD_ROWS;++r)renderRow(r,true);state_=LCD_STARTUP; }
void DisplayManager::setText(uint8_t row,const char *s) { if(row>=LCD_ROWS)return; const char *value=s?s:""; if(!strcmp(text_[row],value))return; snprintf(text_[row],sizeof(text_[row]),"%s",value); offsets_[row]=0; renderRow(row,true); }
void DisplayManager::renderRow(uint8_t row,bool force) {
  if(!ready_||!lcd_||row>=LCD_ROWS)return;
  char converted[96]; uint8_t n=0; const char *p=text_[row]; while(*p&&n<sizeof(converted)-1)converted[n++]=lcdChar(p); converted[n]='\0';
  // Keep column 0 empty as a temporary workaround for the reported clipped
  // first character. All actual row text begins at LCD column 1.
  constexpr uint8_t TEXT_COLUMNS=LCD_COLUMNS-1;
  const size_t len=strlen(converted); char out[LCD_COLUMNS+1]; out[0]=' ';
  if(len<=TEXT_COLUMNS){memcpy(out+1,converted,len);memset(out+1+len,' ',TEXT_COLUMNS-len);}
  else { const size_t cycle=len+3; const size_t start=offsets_[row]%cycle; for(uint8_t i=0;i<TEXT_COLUMNS;++i){size_t at=(start+i)%cycle;out[i+1]=(at<len)?converted[at]:' ';} }
  out[LCD_COLUMNS]='\0'; if(!force&&memcmp(rows_[row],out,sizeof(out))==0)return;
  lcd_->setCursor(0,row);for(uint8_t i=0;i<LCD_COLUMNS;++i)lcd_->write((uint8_t)out[i]);memcpy(rows_[row],out,sizeof(out));
}
void DisplayManager::displayShowRow(uint8_t r,const char *s){setText(r,s);}
void DisplayManager::displayShowMessage(const char *a,const char *b,LcdScreenState state){state_=state;setText(0,a);setText(1,b);}
void DisplayManager::displayShowIdle(const char *a,const char *b){displayShowMessage(a,b,LCD_IDLE);}
void DisplayManager::displayShowTime(const char *a,const char *b){if(state_==LCD_IDLE){setText(0,a);setText(1,b);}}
void DisplayManager::displaySelfTest(){displayShowMessage("TEST LCD 16X2","PRET",LCD_STARTUP);}
void DisplayManager::displaySetEnrollmentScreen(LcdScreenState s,const char *a,const char *b){if(s!=LCD_ENROLL_FIRST&&s!=LCD_ENROLL_REMOVE&&s!=LCD_ENROLL_SECOND)s=LCD_ERROR;displayShowMessage(a,b,s);}
void DisplayManager::update(){
  const uint32_t now=millis();
  if(!ready_ || static_cast<uint32_t>(now-lastScrollAt_)<450) return;
  lastScrollAt_=now;
  for(uint8_t r=0;r<LCD_ROWS;++r){
    const char *p=text_[r]; uint8_t n=0;
    while(*p && n<95){lcdChar(p); ++n;}
    if(n>LCD_COLUMNS-1){
      offsets_[r]=(offsets_[r]+1)%(n+3);
      renderRow(r);
    }
  }
}
