#include "network_manager.h"
#include "config.h"
#include <WiFi.h>
#include <time.h>

// Local credentials are loaded from ignored secrets.h; never log the password.
#if defined(SMART_WIFI_SSID) && defined(SMART_WIFI_PASSWORD)
#define WIFI_READY 1
#else
#define WIFI_READY 0
#endif
void SchoolNetworkManager::begin(){
#if WIFI_READY
  configured_=true;
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(SMART_WIFI_SSID,SMART_WIFI_PASSWORD);
  Serial.println("Wi-Fi connection attempt started; credentials hidden.");
  nextAttemptAt_=millis()+10000;
#else
  configured_=false;WiFi.mode(WIFI_OFF);Serial.println("Wi-Fi non configure; aucune cle dans le firmware.");
#endif
}
void SchoolNetworkManager::update(){
#if WIFI_READY
  if(WiFi.status()==WL_CONNECTED){
    if(!connectionReported_){
      connectionReported_=true;
      // Bootstrap TLS certificate-date checking only. Scans use authenticated
      // server UTC / previously synchronized RTC, never this NTP result alone.
      configTime(0,0,"pool.ntp.org","time.google.com");
      const String stationMac=WiFi.macAddress();
      const String ip=WiFi.localIP().toString();
      Serial.printf("Wi-Fi connected; ESP32 station MAC=%s IP=%s RSSI=%ld dBm\n",stationMac.c_str(),ip.c_str(),(long)WiFi.RSSI());
    }
    return;
  }
  if(connectionReported_){Serial.println("Wi-Fi disconnected; reconnecting with bounded interval.");connectionReported_=false;}
  if(static_cast<int32_t>(millis()-nextAttemptAt_)>=0){WiFi.disconnect();WiFi.begin(SMART_WIFI_SSID,SMART_WIFI_PASSWORD);nextAttemptAt_=millis()+15000;Serial.println("Wi-Fi reconnect attempt started.");}
#endif
}
bool SchoolNetworkManager::connected()const{return WiFi.status()==WL_CONNECTED;}
const char *SchoolNetworkManager::statusFrench()const{return connected()?"CONNECTE":configured_?"CONNEXION EN COURS":"WIFI NON CONFIGURE";}
