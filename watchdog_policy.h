#ifndef WATCHDOG_POLICY_H
#define WATCHDOG_POLICY_H
#include <stdint.h>
#define WATCHDOG_REARM_MS (30UL*60UL*1000UL)
typedef struct { uint32_t healthy_since; uint8_t healthy_started; } WatchdogRecovery;
static void watchdog_recovery_clear(WatchdogRecovery *s){s->healthy_since=0;s->healthy_started=0;}
static int watchdog_recovery_ready(WatchdogRecovery *s,uint32_t now,int accepted){
  if(!accepted){watchdog_recovery_clear(s);return 0;}
  if(!s->healthy_started){s->healthy_started=1;s->healthy_since=now;return 0;}
  return (uint32_t)(now-s->healthy_since)>=WATCHDOG_REARM_MS;
}
static int watchdog_timed_out(uint32_t now,uint32_t last,uint32_t timeout){return (uint32_t)(now-last)>timeout;}
#endif
