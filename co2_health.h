#ifndef CO2_HEALTH_H
#define CO2_HEALTH_H
/* Standalone, bounded detector shared by the ESP8266 and host simulations.
 * One valid raw UART/PWM pair per minute. T/RH are optional hints only.
 * A high or flat value alone never authorizes a reset. */
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <stdlib.h>

#define CH_HISTORY 180
#define CH_SAMPLE_MS 60000UL
#define CH_MAX_GAP_MS 150000UL
#define CH_INVALID_ENV ((int16_t)-32768)
#define CH_LEARNING_MINUTES 120
#define CH_CANDIDATE_MAX_MS (6UL * 60UL * 60UL * 1000UL)
#define CH_QUIET_MS (90UL * 60UL * 1000UL)
#define CH_CONFIRM_MS (120UL * 60UL * 1000UL)
#define CH_SUPPORT_QUIET_MS (60UL * 60UL * 1000UL)
#define CH_SUPPORT_CONFIRM_MS (90UL * 60UL * 1000UL)
#define CH_COOLDOWN_SECONDS (12UL * 60UL * 60UL)
#define CH_MIN_VALID_EPOCH 1704067200UL
#define CH_AUTO_RESET_MIN_PPM 1500.0f /* 5-minute UART mean; not a fault by itself */
/* Advisory only: never authorizes or accelerates the high-tier reset. */
#define CH_ADVISORY_MIN_PPM 1000.0f
#define CH_ADVISORY_CLEAR_PPM 970.0f
#define CH_ADVISORY_QUIET_MS (30UL * 60UL * 1000UL)

typedef enum { CH_LEARNING, CH_NORMAL, CH_SUSPECT, CH_CONFIRMED } CHState;
typedef struct {
  uint16_t co2[CH_HISTORY];
  int16_t temperature[CH_HISTORY], humidity[CH_HISTORY];
  uint16_t next, count;
  uint32_t last_sample_ms, candidate_ms, quiet_ms;
  uint8_t has_sample, candidate, quiet, support, ready;
  float pre_step, noise, cumulative, step_size, range30;
  CHState state;
  uint32_t advisory_quiet_ms;
  float advisory_range30, advisory_trend30;
  uint8_t advisory_tracking, advisory_quiet, advisory_suspect, advisory_env;
} CO2Health;

static void ch_init(CO2Health *s) { memset(s, 0, sizeof(*s)); s->noise = 2.0f; s->state=CH_LEARNING; }
static float ch_abs(float x) { return x < 0 ? -x : x; }
static uint16_t ch_idx(const CO2Health *s, uint16_t back) { return (uint16_t)((s->next + CH_HISTORY - 1U - back) % CH_HISTORY); }
static float ch_mean(const CO2Health *s, uint16_t back, uint16_t n) {
  uint32_t sum=0; for(uint16_t i=0;i<n;++i) sum+=s->co2[ch_idx(s,back+i)]; return (float)sum/n;
}
static float ch_env_mean(const CO2Health *s, int temp, uint16_t back, uint16_t n, int *valid) {
  int32_t sum=0; *valid=1;
  for(uint16_t i=0;i<n;++i) { uint16_t idx=ch_idx(s,back+i); int16_t x=temp?s->temperature[idx]:s->humidity[idx]; if(x==CH_INVALID_ENV){*valid=0;return 0;} sum+=x; }
  return (float)sum/(100.0f*n);
}
static void ch_clear_history(CO2Health *s) { ch_init(s); }
static void ch_clear_advisory(CO2Health *s) {
  s->advisory_tracking=0; s->advisory_quiet=0; s->advisory_suspect=0;
  s->advisory_env=0; s->advisory_quiet_ms=0; s->advisory_range30=0; s->advisory_trend30=0;
}
/* An elevated, quiet reading may be normal. Record suspicion only; never
 * modify the high-tier candidate, cooldown, readiness, or sensor readings. */
static void ch_observe_advisory(CO2Health *s, uint32_t now) {
  if(s->count<30) return;
  float recent=ch_mean(s,0,5), older=ch_mean(s,25,5);
  if(recent>=CH_AUTO_RESET_MIN_PPM || recent<CH_ADVISORY_CLEAR_PPM) { ch_clear_advisory(s); return; }
  if(!s->advisory_tracking) {
    if(recent<CH_ADVISORY_MIN_PPM) return;
    s->advisory_tracking=1;
  }
  uint16_t lo=65535,hi=0;
  for(uint16_t i=0;i<30;++i) { uint16_t x=s->co2[ch_idx(s,i)]; if(x<lo)lo=x; if(x>hi)hi=x; }
  s->advisory_range30=(float)(hi-lo);
  s->advisory_trend30=recent-older;
  float range_limit=s->noise*12.0f; if(range_limit<80.0f)range_limit=80.0f; if(range_limit>140.0f)range_limit=140.0f;
  float trend_limit=s->noise*4.0f; if(trend_limit<18.0f)trend_limit=18.0f; if(trend_limit>20.0f)trend_limit=20.0f;
  int stable=(s->advisory_range30<=range_limit && ch_abs(s->advisory_trend30)<=trend_limit);
  if(stable) {
    if(!s->advisory_quiet) { s->advisory_quiet=1; s->advisory_quiet_ms=now; }
    s->advisory_suspect=(uint32_t)(now-s->advisory_quiet_ms)>=CH_ADVISORY_QUIET_MS;
  } else { s->advisory_quiet=0; s->advisory_suspect=0; s->advisory_quiet_ms=0; }
  int a,b,c,d; float t1=ch_env_mean(s,1,0,5,&a), t0=ch_env_mean(s,1,25,5,&b);
  float h1=ch_env_mean(s,0,0,5,&c), h0=ch_env_mean(s,0,25,5,&d);
  s->advisory_env=(a&&b&&ch_abs(t1-t0)>=0.8f)||(c&&d&&ch_abs(h1-h0)>=0.8f);
}
static int ch_cooldown_allowed(uint32_t now_epoch, uint32_t last_epoch) {
  if(now_epoch<CH_MIN_VALID_EPOCH) return 0;
  if(last_epoch==0) return 1;
  if(now_epoch<last_epoch) return 0;
  return now_epoch-last_epoch>=CH_COOLDOWN_SECONDS;
}
/* Return 1 only when a newly due sample was processed. Invalid input ages out
 * the history after a gap; it cannot sustain suspicion or authorize reset. */
static int ch_observe(CO2Health *s, uint32_t now, int uart, int pwm, float temp, float humidity, int env_valid) {
  if(s->has_sample && (uint32_t)(now-s->last_sample_ms)>CH_MAX_GAP_MS) ch_clear_history(s);
  if(uart < 250 || uart > 5500 || pwm < 0 || pwm > 5500) { ch_clear_advisory(s); return 0; }
  int allowed = uart/5; if(allowed < 200) allowed=200;
  if(abs(uart-pwm)>allowed) { ch_clear_advisory(s); return 0; } /* disagreement inhibits reset */
  if(s->has_sample && (uint32_t)(now-s->last_sample_ms)<CH_SAMPLE_MS) return 0;
  float old = s->count ? s->co2[ch_idx(s,0)] : (float)uart;
  s->co2[s->next]=(uint16_t)uart;
  int usable_env=env_valid && isfinite(temp) && isfinite(humidity) && temp>=-30 && temp<=60 && humidity>=0 && humidity<=100;
  s->temperature[s->next]=usable_env?(int16_t)(temp*100.0f):CH_INVALID_ENV;
  /* Absolute humidity g/m3, not relative humidity: temperature changes alone
   * can change RH. It is still only a weak environmental clue. */
  float ah=usable_env?(6.112f*(float)exp(17.67f*temp/(temp+243.5f))*humidity*2.1674f/(273.15f+temp)):0;
  s->humidity[s->next]=usable_env && isfinite(ah) && ah>=0 && ah<300?(int16_t)(ah*100.0f):CH_INVALID_ENV;
  s->next=(uint16_t)((s->next+1)%CH_HISTORY); if(s->count<CH_HISTORY) ++s->count;
  s->last_sample_ms=now; s->has_sample=1; s->ready=0;
  float delta=uart-old;
  if(!s->candidate) {
    float d=ch_abs(delta); if(d>30.0f)d=30.0f; s->noise=0.98f*s->noise+0.02f*d;
  }
  /* A simple CUSUM-style statistic reacts to persistent positive change. */
  float slack=s->noise*1.5f; if(slack<2.0f)slack=2.0f;
  s->cumulative += delta-slack; if(s->cumulative<0)s->cumulative=0;
  if(s->cumulative>1000)s->cumulative=1000;
  ch_observe_advisory(s,now);
  if(s->count<30) { s->state=CH_LEARNING; return 1; }
  float recent=ch_mean(s,0,5), before=ch_mean(s,10,5);
  float jump=recent-before; float step_threshold=250.0f;
  if(s->noise*18.0f>step_threshold)step_threshold=s->noise*18.0f;
  if(!s->candidate && recent>=CH_AUTO_RESET_MIN_PPM && jump>=step_threshold && s->cumulative>=150.0f) {
    s->candidate=1; s->candidate_ms=now; s->pre_step=before; s->step_size=jump;
    s->quiet=0; s->support=0;
  }
  if(!s->candidate) { s->state=(s->count<CH_LEARNING_MINUTES)?CH_LEARNING:CH_NORMAL; return 1; }
  if((uint32_t)(now-s->candidate_ms)>CH_CANDIDATE_MAX_MS || recent<=s->pre_step+100.0f) {
    s->candidate=0; s->quiet=0; s->support=0; s->cumulative=0; s->state=CH_NORMAL; return 1;
  }
  uint16_t lo=65535,hi=0;
  for(uint16_t i=0;i<30;++i) { uint16_t x=s->co2[ch_idx(s,i)]; if(x<lo)lo=x; if(x>hi)hi=x; }
  s->range30=(float)(hi-lo);
  float limit=s->noise*12.0f; if(limit<80.0f)limit=80.0f; if(limit>140.0f)limit=140.0f;
  float older=ch_mean(s,25,5);
  /* The historical offset event varied by ~15–19 ppm across 25 minutes;
   * permit that weak trend while rejecting a sustained 1 ppm/min rise. */
  float trendLimit=s->noise*4.0f; if(trendLimit<18.0f)trendLimit=18.0f; if(trendLimit>20.0f)trendLimit=20.0f;
  int stable=(s->range30<=limit && ch_abs(recent-older)<=trendLimit && recent>=s->pre_step+200.0f);
  if(stable) { if(!s->quiet){s->quiet=1;s->quiet_ms=now;} }
  else s->quiet=0;
  /* A temperature or absolute-humidity change in either direction adds context. */
  int a,b,c,d; float t1=ch_env_mean(s,1,0,5,&a), t0=ch_env_mean(s,1,25,5,&b);
  float h1=ch_env_mean(s,0,0,5,&c), h0=ch_env_mean(s,0,25,5,&d);
  if((a&&b&&ch_abs(t1-t0)>=0.8f)||(c&&d&&ch_abs(h1-h0)>=0.8f)) s->support=1;
  s->state=(recent>=CH_AUTO_RESET_MIN_PPM)?CH_SUSPECT:CH_NORMAL;
  uint32_t age=now-s->candidate_ms, quiet=now-s->quiet_ms;
  if(s->count>=CH_LEARNING_MINUTES && recent>=CH_AUTO_RESET_MIN_PPM && s->quiet &&
     ((age>=CH_CONFIRM_MS && quiet>=CH_QUIET_MS) ||
      (s->support && age>=CH_SUPPORT_CONFIRM_MS && quiet>=CH_SUPPORT_QUIET_MS))) {
    s->state=CH_CONFIRMED; s->ready=1;
  }
  return 1;
}
#endif
