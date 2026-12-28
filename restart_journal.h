#ifndef RESTART_JOURNAL_H
#define RESTART_JOURNAL_H
#include <stdint.h>
#include <string.h>
/* RTC words 116..127: latest three events while RTC power survives. */
#define RJ_MAGIC 0x524A3031UL
#define RJ_COUNT 3
#define RJ_WATCHDOG_REQUEST 20U
#define RJ_WATCHDOG_CONFIRMED 21U
#define RJ_WATCHDOG_INHIBITED 22U
#define RJ_SENSOR_MANUAL 30U
#define RJ_SENSOR_AUTOMATIC 31U
#define RJ_RECOVERY_BOOT_BASE 100U
#define RJ_RECOVERY_BOOT_UNKNOWN 199U
typedef struct { uint32_t id, epoch, code; } RestartEvent;
typedef struct { uint32_t magic, checksum, sequence; RestartEvent events[RJ_COUNT]; } RestartJournal;
typedef char rj_must_fit_rtc[(sizeof(RestartJournal)==48)?1:-1];
static uint32_t rj_checksum(const RestartJournal *p){const uint8_t*b=(const uint8_t*)p;uint32_t h=2166136261UL;for(unsigned i=0;i<sizeof(*p);++i){uint8_t v=(i>=4&&i<8)?0:b[i];h=(h^v)*16777619UL;}return h;}
static void rj_init(RestartJournal *p){memset(p,0,sizeof(*p));p->magic=RJ_MAGIC;p->checksum=rj_checksum(p);}
static int rj_valid(const RestartJournal *p){return p->magic==RJ_MAGIC&&p->checksum==rj_checksum(p);}
static void rj_append(RestartJournal *p,uint32_t id,uint32_t epoch,uint32_t code){for(unsigned i=1;i<RJ_COUNT;++i)p->events[i-1]=p->events[i];p->events[RJ_COUNT-1].id=id;p->events[RJ_COUNT-1].epoch=epoch;p->events[RJ_COUNT-1].code=code;p->sequence++;p->checksum=rj_checksum(p);}
static int rj_update(RestartJournal *p,uint32_t id,uint32_t epoch,uint32_t code){for(unsigned i=0;i<RJ_COUNT;++i)if(p->events[i].id==id&&id){p->events[i].epoch=epoch;p->events[i].code=code;p->checksum=rj_checksum(p);return 1;}return 0;}
#endif
