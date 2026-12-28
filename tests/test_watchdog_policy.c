#include <stdio.h>
#include "../watchdog_policy.h"
static int fails;
static void check(const char *n,int ok){printf("%s: %s\n",n,ok?"PASS":"FAIL");if(!ok)++fails;}
int main(void){
  WatchdogRecovery s;watchdog_recovery_clear(&s);
  check("no reset at the five-minute boundary",!watchdog_timed_out(300000,0,300000));
  check("missing accepted readings beyond five minutes trigger guarded request",watchdog_timed_out(300001,0,300000));
  check("accepted readings restart the five-minute grace period",!watchdog_timed_out(600000,599000,300000));
  check("healthy recovery does not rearm immediately",!watchdog_recovery_ready(&s,1000,1));
  check("healthy recovery waits 30 minutes",!watchdog_recovery_ready(&s,1800999,1)&&watchdog_recovery_ready(&s,1801000,1));
  watchdog_recovery_clear(&s);watchdog_recovery_ready(&s,1000,1);watchdog_recovery_ready(&s,1000000,0);
  check("invalid reading breaks the healthy interval",!watchdog_recovery_ready(&s,1801000,1));
  watchdog_recovery_clear(&s);watchdog_recovery_ready(&s,0xffff0000U,1);
  check("rearm duration works through millis wrap",watchdog_recovery_ready(&s,(uint32_t)(0xffff0000U+WATCHDOG_REARM_MS),1));
  printf("failures=%d\n",fails);return fails?1:0;
}
