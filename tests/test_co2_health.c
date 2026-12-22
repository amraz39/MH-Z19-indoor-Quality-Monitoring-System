#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include "../co2_health.h"
static int fails=0;
static void check(const char *name,int condition) { printf("%s: %s\n",name,condition?"PASS":"FAIL"); if(!condition) fails++; }
int main(void) {
 static CO2Health s; int ready=0,suspect=0;
 ch_init(&s);
 for(int i=1;i<=450;i++) { int co2=450+(i<250?i*6:1500); ch_observe(&s,(uint32_t)i*60000,co2,co2,22,55,1); ready|=s.ready; }
 check("gradual rise above 1500 and plateau never auto-resets",!ready);
 ch_init(&s); ready=0; suspect=0; int first=0;
 for(int i=1;i<=400;i++) {int c=1200+(i>=140?600:0)+(i%5-2)*2; ch_observe(&s,(uint32_t)i*60000,c,c,22,55,1); suspect|=s.state==CH_SUSPECT; if(s.ready&&!first) first=i; ready|=s.ready;}
 check("abrupt shift and slightly varying plateau become suspect",suspect);
 check("abrupt shift and persistent plateau authorize only after waiting",ready&&first>=260);
 ch_init(&s); ready=0;
 for(int i=1;i<=400;i++){int c=1200+(i>=140&&i<190?600:0);ch_observe(&s,(uint32_t)i*60000,c,c,22,55,1);ready|=s.ready;}
 check("natural return to baseline clears suspicion without reset",!ready&&!s.candidate);
 ch_init(&s); ready=0;
 for(int i=1;i<=400;i++){int c=i<140?1200:1800-(i-140)*2;if(c<1200)c=1200;ch_observe(&s,(uint32_t)i*60000,c,c,22,55,1);ready|=s.ready;}
 check("steadily falling CO2 after a jump cannot trigger a reset",!ready);
 ch_init(&s); ready=0;
 for(int i=1;i<=400;i++){int c=i<140?1200:1600+(i-140)*2;ch_observe(&s,(uint32_t)i*60000,c,c,22,55,1);ready|=s.ready;}
 check("step followed by continued rise cannot trigger a reset",!ready);
 ch_init(&s); ready=0;
 for(int i=1;i<=400;i++){int c=i<140?1200:1600+(i-140);ch_observe(&s,(uint32_t)i*60000,c,c,22,55,1);ready|=s.ready;}
 check("step followed by a slow one-ppm-per-minute rise does not reset",!ready);
 ch_init(&s); ready=0;
 for(int i=1;i<=400;i++){int c=1200+(i>=140?600:0)+(i%5-2)*2; ch_observe(&s,(uint32_t)i*60000,c,c,0,0,0);ready|=s.ready;}
 check("missing temperature and humidity do not prevent detection",ready);
 ch_init(&s); ready=0;
 for(int i=1;i<=400;i++){int c=1200+(i>=140?600:0); if(i>170&&i<300)ch_observe(&s,(uint32_t)i*60000,-1,-1,22,55,1); else ch_observe(&s,(uint32_t)i*60000,c,c,22,55,1);ready|=s.ready;}
 check("long missing data cannot carry an old candidate into a reset",!ready);
 ch_init(&s); ready=0;
 for(int i=1;i<=400;i++){int c=1200+(i>=140?600:0);ch_observe(&s,(uint32_t)i*60000,c,c+500,22,55,1);ready|=s.ready;}
 check("persistent UART/PWM disagreement blocks reset",!ready);
 ch_init(&s); int warmFirst=0,coldFirst=0;
 for(int i=1;i<=400;i++){int c=1200+(i>=140?600:0)+(i%5-2)*2; float t=i<180?22:24;ch_observe(&s,(uint32_t)i*60000,c,c,t,55,1);if(s.ready&&!warmFirst)warmFirst=i;}
 ch_init(&s);
 for(int i=1;i<=400;i++){int c=1200+(i>=140?600:0)+(i%5-2)*2; float t=i<180?22:20;ch_observe(&s,(uint32_t)i*60000,c,c,t,55,1);if(s.ready&&!coldFirst)coldFirst=i;}
 check("warming and cooling both provide optional support",warmFirst>0 && coldFirst>0 && warmFirst<first && coldFirst<first);
 ch_init(&s);ready=0;suspect=0;
 for(int i=1;i<=400;i++){int c=i<140?450:750;ch_observe(&s,(uint32_t)i*60000,c,c,22,55,1);ready|=s.ready;suspect|=s.state==CH_SUSPECT;}
 check("abrupt rise to stable 750 ppm is not suspected or reset",!ready&&!suspect);
 for(int n=0;n<3;n++){
  int bases[3]={450,600,750};ch_init(&s);ready=0;suspect=0;
  for(int i=1;i<=480;i++){int c=bases[n]+(i%5-2);ch_observe(&s,(uint32_t)i*60000,c,c,22,55,1);ready|=s.ready;suspect|=s.state==CH_SUSPECT;}
  char label[80];sprintf(label,"stable %d ppm for eight hours stays normal",bases[n]);check(label,!ready&&!suspect);
 }
 ch_init(&s);ready=0;
 for(int i=1;i<=400;i++){int c=i<140?1100:1499;ch_observe(&s,(uint32_t)i*60000,c,c,22,55,1);ready|=s.ready;}
 check("stable 1499 ppm remains below automatic reset floor",!ready);
 ch_init(&s);ready=0;
 for(int i=1;i<=400;i++){int c=i<140?1100:1500;ch_observe(&s,(uint32_t)i*60000,c,c,22,55,1);ready|=s.ready;}
 check("1500 ppm allows reset only after the remaining evidence",ready);
 /* One-minute UART samples from the recorded 2026-07-02 incident.
  * The log ends after 35 minutes at the high level; later samples below
  * are explicitly synthetic and must not be interpreted as historical. */
 const int july[]={872,871,1802,1806,1774,1778,1783,1800,1815,1815,1813,1821,1827,1826,1834,1835,1836,1837,1839,1838,1840,1838,1835,1837,1828,1816,1821,1815,1812,1804,1808,1806,1807,1811,1830,1837,1854};
 ch_init(&s);ready=0;uint32_t tm=0;
 for(int i=0;i<150;i++){tm+=60000U;ch_observe(&s,tm,872,872,22,55,1);}
 for(unsigned i=0;i<sizeof(july)/sizeof(july[0]);i++){tm+=60000U;ch_observe(&s,tm,july[i],july[i],22,55,1);ready|=s.ready;}
 check("historical July jump and oscillation become suspect without premature reset",s.state==CH_SUSPECT&&!ready);
 for(int i=0;i<140;i++){tm+=60000U;int c=1830+(i%7-3)*3;ch_observe(&s,tm,c,c,22,55,1);ready|=s.ready;}
 check("synthetically extended July-like plateau eventually requests recovery",ready);
 /* The lower tier is advisory only. These simulations do not establish
  * real-world false-positive or fault-detection rates. */
 for(int n=0;n<3;n++){
  int bases[3]={450,600,750}; ch_init(&s); int warning=0;
  for(int i=1;i<=480;i++){int c=bases[n]+(i%5-2);ch_observe(&s,(uint32_t)i*60000,c,c,22,55,1);warning|=s.advisory_suspect;}
  char label[100];sprintf(label,"lower tier never flags flat %d ppm",bases[n]);check(label,!warning);
 }
 ch_init(&s);int warning=0;ready=0;int firstWarning=0;
 for(int i=1;i<=180;i++){int c=1050+(i%7-3)*2;ch_observe(&s,(uint32_t)i*60000,c,c,22,55,1);if(s.advisory_suspect&&!firstWarning)firstWarning=i;warning|=s.advisory_suspect;ready|=s.ready;}
 check("mildly oscillating 1050 plateau raises only a delayed advisory",warning&&!ready&&firstWarning>=60);
 ch_init(&s);warning=0;ready=0;
 for(int i=1;i<=400;i++){int c=800+i*2;ch_observe(&s,(uint32_t)i*60000,c,c,22,55,1);warning|=s.advisory_suspect;ready|=s.ready;}
 check("ongoing normal rise does not cause a lower-tier warning or reset",!warning&&!ready);
 ch_init(&s);warning=0;
 for(int i=1;i<=55;i++){ch_observe(&s,(uint32_t)i*60000,1050,1050,22,55,1);warning|=s.advisory_suspect;}
 check("short plateau does not immediately trigger advisory",!warning);
 for(int i=56;i<=100;i++)ch_observe(&s,(uint32_t)i*60000,1050,1050,22,55,1);
 check("advisory starts after the sustained plateau",s.advisory_suspect);
 for(int i=101;i<=140;i++){int c=1050-(i-100)*4;ch_observe(&s,(uint32_t)i*60000,c,c,22,55,1);}
 check("a sustained drop clears lower-tier advisory",!s.advisory_suspect&&!s.advisory_tracking);
 ch_init(&s);
 for(int i=1;i<=100;i++)ch_observe(&s,(uint32_t)i*60000,1050,1050,22,55,1);
 ch_observe(&s,101U*60000U,-1,-1,22,55,1);
 check("invalid UART or PWM immediately clears lower-tier advisory",!s.advisory_suspect&&!s.advisory_tracking);
 ch_init(&s);
 for(int i=1;i<=100;i++)ch_observe(&s,(uint32_t)i*60000,1050,1050,22,55,1);
 ch_observe(&s,101U*60000U,1050,1500,22,55,1);
 check("UART/PWM disagreement clears lower-tier advisory",!s.advisory_suspect&&!s.advisory_tracking);
 ch_init(&s);int warmHint=0,coldHint=0;
 for(int i=1;i<=100;i++){float t=i<75?22:24;ch_observe(&s,(uint32_t)i*60000,1050,1050,t,55,1);warmHint|=s.advisory_env;}
 ch_init(&s);
 for(int i=1;i<=100;i++){float t=i<75?22:20;ch_observe(&s,(uint32_t)i*60000,1050,1050,t,55,1);coldHint|=s.advisory_env;}
 check("warming and cooling both provide optional advisory context",warmHint&&coldHint);
 ch_init(&s);warning=0;ready=0;
 for(int i=1;i<=180;i++){ch_observe(&s,(uint32_t)i*60000,1050,1050,0,0,0);warning|=s.advisory_suspect;ready|=s.ready;}
 check("missing environmental sensors do not stop advisory or cause a reset",warning&&!ready);
 ch_init(&s);warning=0;
 for(int i=1;i<=180;i++){ch_observe(&s,(uint32_t)i*60000,1500,1500,22,55,1);warning|=s.advisory_suspect;}
 check("lower-tier advisory does not overlap high-tier range",!warning);
 ch_init(&s);
 ch_observe(&s,0xffff0000U,600,600,22,55,1);
 ch_observe(&s,(uint32_t)(0xffff0000U+60000U),600,600,22,55,1);
 ch_observe(&s,(uint32_t)(0xffff0000U+120000U),600,600,22,55,1);
 check("millisecond wrap maintains sample history",s.count==3);
 check("cooldown blocks missing and backwards clock",!ch_cooldown_allowed(0,0)&&!ch_cooldown_allowed(1800000000U,1800000001U));
 check("cooldown persists until 12 hours",!ch_cooldown_allowed(1800000000U+43199U,1800000000U)&&ch_cooldown_allowed(1800000000U+43200U,1800000000U));
 printf("failures=%d\n",fails); return fails?1:0;
}

