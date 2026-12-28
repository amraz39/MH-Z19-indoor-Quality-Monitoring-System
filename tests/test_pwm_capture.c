#include <stdio.h>
#include <string.h>
#include "../pwm_capture.h"
static int failures;
static void check(const char *s,int ok){printf("%s: %s\n",s,ok?"PASS":"FAIL");if(!ok)failures++;}
int main(void){
 PwmCapture s;memset(&s,0,sizeof(s));
 pwm_capture_edge(&s,1000000,1);pwm_capture_edge(&s,1201000,0);pwm_capture_edge(&s,2000000,1);
 check("same-cycle pulse captured",s.sample_high_us==201000&&s.sample_low_us==799000&&s.sequence==1);
 check("known duty cycle conversion",pwm_capture_ppm(s.sample_high_us,s.sample_low_us)==998);
 check("short and long cycles rejected",pwm_capture_ppm(100000,500000)<0&&pwm_capture_ppm(100000,1200000)<0);
 check("invalid short high pulse rejected",pwm_capture_ppm(1000,999000)<0);
 memset(&s,0,sizeof(s));pwm_capture_edge(&s,0xfffcf2c0U,1);pwm_capture_edge(&s,0xfffffdE8U,0);pwm_capture_edge(&s,0x000c3500U,1);
 check("micros wrap preserves durations",s.sample_high_us==199464U&&s.sample_low_us==800536U&&s.sequence==1);
 memset(&s,0,sizeof(s));pwm_capture_edge(&s,100,0);pwm_capture_edge(&s,200,1);check("first incomplete pulse ignored",s.sequence==0);
 printf("failures=%d\n",failures);return failures?1:0;
}

