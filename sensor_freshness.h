#ifndef SENSOR_FRESHNESS_H
#define SENSOR_FRESHNESS_H
#include <stdint.h>
#define SENSOR_COLD_WARMUP_MS 180000UL
#define ENV_FRESHNESS_MS 15000UL
/* A watchdog/software reset normally leaves the sensor powered, and may
 * restore a recent checkpoint. Power-on/external/unknown boots are conservative. */
static int sensor_cold_boot(uint8_t reason){return reason==0||reason==5||reason==6||reason==255;}
static int sensor_cold_warming(int cold,uint32_t now,uint32_t start){return cold && (uint32_t)(now-start)<SENSOR_COLD_WARMUP_MS;}
static int sensor_fresh(int seen,uint32_t now,uint32_t last,uint32_t limit){return seen && (uint32_t)(now-last)<=limit;}
#endif
