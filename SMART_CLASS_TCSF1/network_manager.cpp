#include "network_manager.h"
#include "config.h"
#include <WiFi.h>

// Credentials can be supplied by a private build config; none are stored here.
#if defined(SMART_WIFI_SSID) && defined(SMART_WIFI_PASSWORD)
#define WIFI_READY 1
#else
#define WIFI_READY 0
#endif
void SchoolNetworkManager::begin(){
#if WIFI_READY
  configured_=true;WiFi.mode(WIFI_STA);WiFi.begin(SMART_WIFI_SSID,SMART_WIFI_PASSWORD);nextAttemptAt_=millis()+10000;
#else
  configured_=false;WiFi.mode(WIFI_OFF);Serial.println("Wi-Fi non configure; aucune cle dans le firmware.");
#endif
}
void SchoolNetworkManager::update(){
#if WIFI_READY
  if(WiFi.status()!=WL_CONNECTED&&millis()>=nextAttemptAt_){WiFi.disconnect();WiFi.begin(SMART_WIFI_SSID,SMART_WIFI_PASSWORD);nextAttemptAt_=millis()+15000;}
#endif
}
bool SchoolNetworkManager::connected()const{return WiFi.status()==WL_CONNECTED;}
const char *SchoolNetworkManager::statusFrench()const{return connected()?"CONNECTE":configured_?"CONNEXION EN COURS":"WIFI NON CONFIGURE";}
