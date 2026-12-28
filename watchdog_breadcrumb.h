#ifndef WATCHDOG_BREADCRUMB_H
#define WATCHDOG_BREADCRUMB_H
#include <stdint.h>
/* Stored in bytes 1..3 of checkpoint's final aligned RTC word. */
enum WatchdogStage { WB_NONE=0, WB_IDLE=1, WB_NETWORK=2, WB_NTP=3,
 WB_ENVIRONMENT=4, WB_PWM=5, WB_UART=6, WB_HEALTH=7, WB_PUBLISH=8, WB_BOOT=9 };
static uint32_t wb_encode(uint32_t oldword,uint8_t stage){
  return (oldword & 0xffU) | ((uint32_t)0xB7U << 8) | ((uint32_t)stage << 16) | ((uint32_t)(stage ^ 0xD3U) << 24);
}
static uint8_t wb_decode(uint32_t word){
  uint8_t magic=(uint8_t)(word>>8), stage=(uint8_t)(word>>16), check=(uint8_t)(word>>24);
  return magic==0xB7U && stage>=WB_IDLE && stage<=WB_BOOT && check==(uint8_t)(stage^0xD3U)?stage:WB_NONE;
}
static const char *wb_name(uint8_t stage){switch(stage){
 case WB_IDLE:return "between traced operations"; case WB_NETWORK:return "WiFi/Blynk connection";
 case WB_NTP:return "NTP update"; case WB_ENVIRONMENT:return "temperature/humidity read";
 case WB_PWM:return "CO2 PWM read";case WB_UART:return "CO2 UART read";
 case WB_HEALTH:return "CO2 health check and checkpoint";case WB_PUBLISH:return "Blynk data publication";
 case WB_BOOT:return "startup";default:return "unavailable";}}
#endif
