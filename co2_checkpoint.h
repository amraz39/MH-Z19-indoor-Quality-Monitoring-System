#ifndef CO2_CHECKPOINT_H
#define CO2_CHECKPOINT_H
#include "co2_health.h"

/* RTC user words 32..111 (320 bytes); words 0..31 are reserved for the
 * ESP8266 OTA bootloader, and words 112..127 belong to our guards/journal.
 * This is a corruption check, not an authentication mechanism. */
#define CH_CHECKPOINT_MAGIC 0x43483231UL
#define CH_CHECKPOINT_MAX_AGE_S 120UL
#define CH_PACKED_BYTES 296U
/* 180 thirteen-bit samples occupy bytes 0..292. Bytes 293..295 store a
 * separately checked watchdog breadcrumb; treat them as zero for the
 * original checksum so existing zero-filled checkpoints remain compatible. */
#define CH_BREADCRUMB_OFFSET 293U
typedef char ch_samples_fit_before_breadcrumb[((CH_HISTORY * 13U + 7U) / 8U <= CH_BREADCRUMB_OFFSET)?1:-1];
typedef struct {
  uint32_t magic, checksum, saved_epoch;
  uint16_t count, noise100, pre10, step10, flags, reserved;
  uint8_t packed[CH_PACKED_BYTES];
} CHCheckpoint;
typedef char ch_checkpoint_must_fit_rtc[(sizeof(CHCheckpoint)==320)?1:-1];

static uint32_t ch_checkpoint_checksum(const CHCheckpoint *p) {
  const uint8_t *b=(const uint8_t *)p; uint32_t h=2166136261UL;
  for(unsigned i=0;i<sizeof(*p);++i) { uint8_t v=((i>=4 && i<8) || i>=sizeof(*p)-3U)?0:b[i]; h=(h^v)*16777619UL; }
  return h;
}
static void ch_checkpoint_pack(CHCheckpoint *p,const CO2Health *s,uint32_t epoch) {
  memset(p,0,sizeof(*p));p->magic=CH_CHECKPOINT_MAGIC;p->saved_epoch=epoch;p->count=s->count;
  p->noise100=(uint16_t)(s->noise*100.0f+0.5f);
  if(s->candidate) {p->flags=1;p->pre10=(uint16_t)(s->pre_step*10.0f+0.5f);p->step10=(uint16_t)(s->step_size*10.0f+0.5f);}
  for(uint16_t i=0;i<s->count;++i) {
    uint16_t value=s->co2[ch_idx(s,(uint16_t)(s->count-1U-i))];
    for(unsigned bit=0;bit<13;++bit) if(value & (1U<<bit)) { unsigned at=(unsigned)i*13U+bit;p->packed[at>>3]|=(uint8_t)(1U<<(at&7)); }
  }
  p->checksum=ch_checkpoint_checksum(p);
}
static uint16_t ch_checkpoint_value(const CHCheckpoint *p,unsigned index) {
  uint16_t value=0;for(unsigned bit=0;bit<13;++bit){unsigned at=index*13U+bit;if(p->packed[at>>3]&(1U<<(at&7)))value|=(uint16_t)(1U<<bit);}return value;
}
/* Only a recent, valid checkpoint followed by a plausible fresh sensor pair
 * is restored. Candidate timers restart: a reboot cannot accelerate recovery. */
static int ch_checkpoint_restore(CO2Health *s,const CHCheckpoint *p,uint32_t epoch,uint32_t now,int uart,int pwm,uint32_t last_soft_epoch) {
  if(p->magic!=CH_CHECKPOINT_MAGIC||p->checksum!=ch_checkpoint_checksum(p)||p->count==0||p->count>CH_HISTORY||p->flags>1||p->reserved!=0) return 0;
  if(epoch<CH_MIN_VALID_EPOCH||p->saved_epoch<CH_MIN_VALID_EPOCH||epoch<p->saved_epoch||epoch-p->saved_epoch>CH_CHECKPOINT_MAX_AGE_S) return 0;
  if(last_soft_epoch && p->saved_epoch<=last_soft_epoch) return 0;
  if(p->noise100>3000||uart<250||uart>5500||pwm<0||pwm>5500) return 0;
  int allowed=uart/5;if(allowed<200)allowed=200;if(abs(uart-pwm)>allowed)return 0;
  if(p->flags && (p->count<30||p->pre10<2500||p->pre10>55000||p->step10<2500||p->step10>52500))return 0;
  for(unsigned i=0;i<p->count;++i){uint16_t v=ch_checkpoint_value(p,i);if(v<250||v>5500)return 0;}
  if(abs(uart-(int)ch_checkpoint_value(p,p->count-1U))>allowed)return 0;
  ch_init(s);
  for(unsigned i=0;i<p->count;++i){s->co2[i]=ch_checkpoint_value(p,i);s->temperature[i]=CH_INVALID_ENV;s->humidity[i]=CH_INVALID_ENV;}
  s->count=p->count;s->next=(uint16_t)(p->count%CH_HISTORY);s->noise=(float)p->noise100/100.0f;
  s->has_sample=1;s->last_sample_ms=(uint32_t)(now-(epoch-p->saved_epoch)*1000UL);
  if(p->flags){s->candidate=1;s->candidate_ms=now;s->pre_step=(float)p->pre10/10.0f;s->step_size=(float)p->step10/10.0f;s->state=CH_SUSPECT;}
  else s->state=s->count<CH_LEARNING_MINUTES?CH_LEARNING:CH_NORMAL;
  return 1;
}
#endif
