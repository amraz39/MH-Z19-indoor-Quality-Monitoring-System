#ifndef PWM_CAPTURE_H
#define PWM_CAPTURE_H
#include <stdint.h>
/* All fields are shared with an interrupt handler. Caller must snapshot them
 * with interrupts briefly disabled. Unsigned subtraction tolerates wrap. */
typedef struct {
  volatile uint32_t rise_us, fall_us, high_us, sample_high_us, sample_low_us, sample_us, sequence;
  volatile uint8_t has_rise, has_fall;
} PwmCapture;
#if defined(__GNUC__)
#define PWM_INLINE static inline __attribute__((always_inline))
#else
#define PWM_INLINE static inline
#endif
PWM_INLINE void pwm_capture_edge(volatile PwmCapture *s, uint32_t now, int high) {
  if(high) {
    if(s->has_rise && s->has_fall) {
      s->sample_high_us=s->high_us; s->sample_low_us=now-s->fall_us;
      s->sample_us=now; ++s->sequence;
    }
    s->rise_us=now; s->has_rise=1; s->has_fall=0;
  } else if(s->has_rise && !s->has_fall) {
    s->fall_us=now; s->high_us=now-s->rise_us; s->has_fall=1;
  }
}
static int pwm_capture_ppm(uint32_t high_us,uint32_t low_us) {
  uint32_t high_ms=high_us/1000U, low_ms=low_us/1000U, cycle_ms=high_ms+low_ms;
  if(cycle_ms<850U||cycle_ms>1150U||high_ms<2U||cycle_ms<=4U) return -1;
  int ppm=(int)(5000.0f*(float)(high_ms-2U)/(float)(cycle_ms-4U));
  return ppm>=0 && ppm<=5500?ppm:-1;
}
#endif
