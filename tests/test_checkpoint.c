#include <stdio.h>
#include "../co2_checkpoint.h"
#include "../watchdog_breadcrumb.h"
#include "../restart_journal.h"
static int fails;
static void check(const char *n,int ok){printf("%s: %s\n",n,ok?"PASS":"FAIL");if(!ok)++fails;}
int main(void){
  static CO2Health source,restored;static CHCheckpoint p, corrupt;uint32_t epoch=1800000000U;
  ch_init(&source);
  for(int i=1;i<=200;++i)ch_observe(&source,(uint32_t)i*60000U,1000+(i%13),1000+(i%13),22,55,1);
  ch_checkpoint_pack(&p,&source,epoch);
  check("checkpoint fits reserved RTC region",sizeof(p)==320);
  { const uint8_t *b=(const uint8_t*)&p; uint32_t legacy=2166136261UL;
    for(unsigned i=0;i<sizeof(p);++i){uint8_t v=(i>=4&&i<8)?0:b[i];legacy=(legacy^v)*16777619UL;}
    check("existing zero-filled checkpoint checksum remains compatible",legacy==p.checksum); }
  uint32_t word = 0x5aU, traced = wb_encode(word, WB_PWM);
  check("breadcrumb preserves packed sample byte", (traced & 255U)==0x5aU);
  check("breadcrumb identifies last operation", wb_decode(traced)==WB_PWM);
  check("breadcrumb detects corrupted stage", wb_decode(traced ^ 0x10000UL)==WB_NONE);
  corrupt=p;corrupt.packed[293]=(uint8_t)(traced>>8);corrupt.packed[294]=(uint8_t)(traced>>16);corrupt.packed[295]=(uint8_t)(traced>>24);
  check("breadcrumb does not invalidate checkpoint", ch_checkpoint_restore(&restored,&corrupt,epoch+30,10000U,1005,1005,0));
  int ok=ch_checkpoint_restore(&restored,&p,epoch+30,10000U,1005,1005,0);
  int same=ok && restored.count==180 && restored.noise>=0 && !restored.candidate && !restored.ready;
  for(unsigned i=0;same&&i<source.count;++i)same=source.co2[ch_idx(&source,i)]==restored.co2[ch_idx(&restored,i)];
  check("fresh software restart restores exact sample order",same);
  check("restored environment is unknown, not invented",restored.temperature[ch_idx(&restored,0)]==CH_INVALID_ENV);
  corrupt=p;corrupt.packed[20]^=1;
  check("corrupt checkpoint rejected",!ch_checkpoint_restore(&restored,&corrupt,epoch+30,10000U,1005,1005,0));
  check("stale checkpoint rejected",!ch_checkpoint_restore(&restored,&p,epoch+121,10000U,1005,1005,0));
  check("invalid or backwards clock rejected",!ch_checkpoint_restore(&restored,&p,0,10000U,1005,1005,0)&&!ch_checkpoint_restore(&restored,&p,epoch-1,10000U,1005,1005,0));
  check("a later sensor reset prevents restoring old samples",!ch_checkpoint_restore(&restored,&p,epoch+30,10000U,1005,1005,epoch));
  check("missing and disagreeing sensor paths block restoration",!ch_checkpoint_restore(&restored,&p,epoch+30,10000U,-1,1005,0)&&!ch_checkpoint_restore(&restored,&p,epoch+30,10000U,1005,1500,0));
  check("a major change after restart prevents restoration",!ch_checkpoint_restore(&restored,&p,epoch+30,10000U,1600,1600,0));
  ch_init(&source);
  for(int i=1;i<=200;++i){int v=i<140?1200:1800;ch_observe(&source,(uint32_t)i*60000U,v,v,22,55,1);}
  check("test reaches high candidate",source.candidate);
  ch_checkpoint_pack(&p,&source,epoch);
  ok=ch_checkpoint_restore(&restored,&p,epoch+30,10000U,1800,1800,0);
  check("candidate survives but confirmation timers restart",ok&&restored.candidate&&!restored.ready&&!restored.quiet&&restored.candidate_ms==10000U);
  for(int i=1;i<=20;++i)ch_observe(&restored,10000U+(uint32_t)i*60000U,1800,1800,22,55,1);
  check("restored candidate cannot immediately reset",!restored.ready);
  RestartJournal j; rj_init(&j);for(unsigned i=1;i<=4;++i)rj_append(&j,i,epoch+i,i);
  check("journal keeps three latest events",rj_valid(&j)&&j.events[0].id==2&&j.events[2].id==4&&sizeof(j)==48);
  check("restart confirmation updates the same event without creating a duplicate",rj_update(&j,4,epoch+4,RJ_WATCHDOG_CONFIRMED)&&j.events[2].id==4&&j.events[2].code==RJ_WATCHDOG_CONFIRMED&&j.events[1].id==3&&rj_valid(&j));
  check("unexpected boot reason can be attached to that same event",rj_update(&j,4,epoch+4,RJ_RECOVERY_BOOT_BASE+2)&&j.events[2].id==4&&j.events[2].code==102&&rj_valid(&j));
  j.events[1].epoch++;
  check("journal rejects corruption",!rj_valid(&j));
  printf("failures=%d\n",fails);return fails?1:0;
}
