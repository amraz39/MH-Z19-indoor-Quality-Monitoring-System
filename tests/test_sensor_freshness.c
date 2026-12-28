#include <stdio.h>
#include "../sensor_freshness.h"
static int failures;
static void check(const char *s,int ok){printf("%s: %s\n",s,ok?"PASS":"FAIL");if(!ok)failures++;}
int main(void){
 check("power-on requires warmup",sensor_cold_boot(0));
 check("external reset requires conservative warmup",sensor_cold_boot(6));
 check("watchdog allows checkpoint recovery",!sensor_cold_boot(1)&&!sensor_cold_boot(3));
 check("warmup ends at three minutes",sensor_cold_warming(1,179999,0)&&!sensor_cold_warming(1,180000,0));
 check("warmup handles millis rollover",sensor_cold_warming(1,50,0xfffffff0U));
 check("missing environment is never fresh",!sensor_fresh(0,100,100,15000));
 check("freshness expires",sensor_fresh(1,15000,0,15000)&&!sensor_fresh(1,15001,0,15000));
 check("freshness handles millis rollover",sensor_fresh(1,20,0xfffffff0U,50));
 printf("failures=%d\n",failures);return failures?1:0;
}
