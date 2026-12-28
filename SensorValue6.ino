/* SensorValue6 - ESP8266, local Blynk 0.6.1 and MH-Z19.
 * Current behavior: adaptive local CO2 fault detection and guarded recovery.
 * See README.md and co2_health.h for current algorithm and limitations.
 * Historical versions are preserved in numbered .OLD files and Git history.
 * Blynk platform/library: MIT licensed by its authors.
 */

#define FIRMWARE_VERSION "6.20.0"
#define BLYNK_PRINT Serial

#include "co2_health.h"
#include "co2_checkpoint.h"
#include "watchdog_breadcrumb.h"
#include "restart_journal.h"
#include "watchdog_policy.h"
#include "pwm_capture.h"
#include "sensor_freshness.h"
#include <ESP8266WiFi.h>
#include <BlynkSimpleEsp8266.h>
#include <SimpleTimer.h>
#include <DHT.h>
#include <NTPClient.h>
#include <WiFiUdp.h>
#include <SoftwareSerial.h>     // [NEW v6.8] MH-Z19 UART cross-check and calibration

/* ============================================================
 * PINS
 * ============================================================ */

#define pwmPin   14             // CO2 PWM input (orig = 16 but it is unstable)
#define DHTPIN   12             // DHT sensor pin
#define DHTTYPE  DHT22

#define ledPinG  2              // GREEN LED
#define ledPinO  4              // ORANGE LED
#define ledPinR  5              // RED LED

/* ============================================================
 * [NEW v6.8] UART PINS FOR MH-Z19 SOFT SERIAL
 * ============================================================
 *
 * Change only the two #defines below to use different GPIOs.
 * No other code needs to change.
 *
 * New wires to add (PWM wire on GPIO14 is unchanged):
 *
 *   MH-Z19 TX  →  GPIO13 (D7)  — receives data from sensor
 *   MH-Z19 RX  →  GPIO15 (D8)  — sends commands to sensor
 *
 * GPIO15 has a 10k pull-down on the board. It stays LOW
 * during boot (required) and is safe as TX after boot.
 *
 * ============================================================ */

#define SW_UART_RX  13          // GPIO13 / D7  ← MH-Z19 TX  (pull-up, boot-safe because UART idles HIGH) / Virtual PIN = 13 (UART CO2 reading / MH-Z19 → ESP8266 → Blynk)
#define SW_UART_TX  15          // GPIO15 / D8  → MH-Z19 RX  (no virtual PIN as this one is used for transmitting commands / ESP8266 → MH-Z19)

/* [NEW v6.8] SoftwareSerial object for MH-Z19 UART */
SoftwareSerial uartSerial(SW_UART_RX, SW_UART_TX);

/* ============================================================
 * CREDENTIALS (in secrets.h file)
 * ============================================================ */

#include "secrets.h"

char auth[] = BLYNK_AUTH;
char ssid[] = WIFI_SSID;
char pass[] = WIFI_PASS;

char server[] = BLYNK_SERVER;
//char server[] = "xxx.xxx.xxx.45";   // AsusTUF Laptop

#define MY_BLYNK_PORT 8084
//#define MY_BLYNK_PORT 8080          // AsusTUF Laptop

/* ============================================================
 * OBJECTS
 * ============================================================ */

DHT dht(DHTPIN, DHTTYPE);

WiFiUDP ntpUDP;
static const long NTP_LOCAL_OFFSET_SECONDS = 3600;
NTPClient timeClient(ntpUDP, "pool.ntp.org", NTP_LOCAL_OFFSET_SECONDS);

SimpleTimer timer;

/* ============================================================
 * VIRTUAL PINS
 * ============================================================ */

int VirtualPinMSG = 3;

/* ============================================================
 * SENSOR VALUES
 * ============================================================ */

float h = 0;
float t = 0;

float smoothTemp = 0;
float smoothHum  = 0;
static bool envHasReading=false, co2Fresh=false;
static uint32_t envLastValidMs=0, coldWarmupStart=0;
static bool coldWarmupRequired=false;
float smoothPPM  = 400;

// lastValidPPM: the last reading that passed ALL validation checks.
// Used as fallback when a reading fails so the exponential smoother
// is never frozen (Bug 2 fix). Updated only on confirmed valid reads.
float lastValidPPM = 400;    // safe outdoor-air starting assumption
float ppm5         = 400;

bool firstStepDone = false;

/* ============================================================
 * DAILY BASELINE TRACKING
 * ============================================================ */

float dailyMinPPM = 5501; // Above the accepted sensor range until the first reading.

unsigned long lastDailyReset = 0;

/* ============================================================
 * [NEW v6.8] ABC STATE TRACKING
 * ============================================================
 *
 * MH-Z19 ships from the factory with ABC enabled (true).
 *
 * Updated by BLYNK_WRITE(V21) when the dashboard toggles it.
 * Written to V21 every sendUptime() cycle so the dashboard
 * button displays this firmware-side assumption after any restart.
 * The sensor state is not read back or independently verified.
 *
 * There is no UART command to READ the current ABC state
 * from the sensor. The firmware tracks it as a software
 * variable initialised to the factory default. After a
 * power cycle the variable resets to true. If ABC was
 * disabled before a restart, BLYNK_WRITE(V21) must be
 * triggered again to re-disable it.
 *
 * ============================================================ */

bool abcEnabled = true;         // [NEW v6.8] true = ABC on (MH-Z19 factory default)

/* ============================================================
 * [NEW v6.8] LAST UART READING — DIAGNOSTIC VARIABLE
 * ============================================================
 *
 * Holds the return value of the most recent readCO2UART()
 * call. Printed in the serial diagnostic block as UART.
 *
 *   >= 0  valid ppm reading via UART
 *   -1    wires not connected, or read failed this cycle
 *
 * ============================================================ */

long lastUartPPM = -1;          // [NEW v6.8] initialised to -1 (not yet read)

/* Advances once per second independently of the five-second sensor cycle.
 * Its change provides unambiguous live ESP8266/Blynk delivery evidence. */
unsigned long telemetryHeartbeat = 0;

/* ============================================================
 * DIAGNOSTIC STATE
 * ============================================================ */

String diagState = "BOOT";

bool hadRecentInvalidMeasurement = false;



/*
 * RATE RECOVERY COUNTER
 *
 * Prevents permanent RATE_REJECT deadlock.
 *
 * Example failure scenario:
 *
 *   1) false spike accepted (891 ppm)
 *   2) real environment returns to 400 ppm
 *   3) delta > 500
 *   4) all future values rejected forever
 *
 * This counter detects repeated consecutive
 * rejections and forces controlled recovery.
 */

int rateRejectCounter = 0;
bool controlledRecoveryActive = false;

/* ============================================================
 * ARRAYS FOR REGRESSION
 * ============================================================ */

float ppmArray[5]  = {0,0,0,0,0};
uint32_t timeArray[5] = {0,0,0,0,0};
bool trendInitialized = false;

int arrayLen = 5;

float lrCoef[2] = {0,0};   // LINEAR REGRESSION OUTPUT

/* ============================================================
 * OUTPUT
 * ============================================================ */

String userMsg;

int counterLoos = 0;

/* ============================================================
 * [NEW v6.7] LAYER 7 — ROLLING MEDIAN OUTLIER REJECTION
 *
 * A circular buffer of MEDIAN_WINDOW raw samples.
 * The median of the buffer is recomputed every cycle
 * and replaces the single raw reading as primary input
 * to the smoother and rate-of-change check.
 *
 * MEDIAN_WINDOW = 5:
 *   - Requires 5 valid readings to warm up (~25 s at 5s interval)
 *   - Immune to up to 2 simultaneous corrupted readings
 *   - Reflects a real sustained change after 3+ cycles at
 *     the new level
 *
 * medianConsensusCount:
 *   Tracks how many consecutive cycles the median has
 *   agreed with the raw reading direction. Used by the
 *   consensus override to accept large genuine changes
 *   that would otherwise be blocked by rate-of-change.
 * ============================================================ */

#define MEDIAN_WINDOW          5
#define MEDIAN_CONSENSUS_COUNT 3    // consecutive agreements to override rate-reject

long medianBuffer[MEDIAN_WINDOW];   // circular raw-ppm buffer
int  medianIdx   = 0;               // current write position
bool medianReady = false;           // true once first full window is collected
int  medianFillCount = 0;           // counts samples until first window is full
int  medianConsensusCount = 0;      // consecutive cycles where raw agrees with median
long lastComputedMedian = -1;       // median value from last cycle (for diagnostics)

/* Exact PWM flatline is an advisory only, never a reset trigger. */
#define STUCK_THRESHOLD         360   // 30 minutes at nominal 5 s; diagnostic only
#define STUCK_MIN_DURATION_MS 1800000UL

#define STUCK_LOW_CO2_THRESHOLD 420   // ppm below which stuck detection is suppressed

long  prevRawForStuck  = -1;        // raw reading in the previous cycle
int   stuckCounter     = 0;         // consecutive identical reading counter
unsigned long stuckSince = 0;       // monotonic elapsed time of identical raw readings
bool  sensorStuck      = false;     // true once STUCK_THRESHOLD reached


/* ============================================================
 * [NEW v6.7] LAYER 9 — FAULT LATCHING
 *
 * Prevents rapid OK/FAULT state oscillation during
 * intermittent sensor or WiFi noise bursts.
 *
 * A fault is latched (faultLatched = true) after
 * FAULT_LATCH_COUNT consecutive bad readings.
 * The latch is released only after FAULT_CLEAR_COUNT
 * consecutive fully-valid readings.
 *
 * While latched, the smoothing alpha is reduced to 0.05
 * so that stray readings cannot shift the displayed value.
 *
 * totalFaultCount / totalMedianRejectCount are
 * lifetime counters for diagnostics — never reset
 * after boot.
 * ============================================================ */

#define FAULT_LATCH_COUNT  5        // consecutive bad reads to latch
#define FAULT_CLEAR_COUNT  3        // consecutive good reads to clear latch

int  consecutiveFaults      = 0;    // current run of bad readings
int  consecutiveGood        = 0;    // current run of good readings
bool faultLatched           = false; // latched fault state
int  totalFaultCount        = 0;    // lifetime bad-reading counter
int  totalMedianRejectCount = 0;    // lifetime median-rejected-spike counter

/* ============================================================
 * [NEW v6.7] LAYER 10 — ADAPTIVE PLAUSIBILITY THRESHOLDS
 *
 * adaptiveRateLimit and adaptiveAlpha are populated each
 * cycle by getAdaptiveRateLimit() and getAdaptiveAlpha()
 * and stored here for diagnostic serial output.
 * ============================================================ */

float adaptiveRateLimit = 500.0f;   // current cycle rate-of-change limit (ppm)
float adaptiveAlpha     = 0.30f;    // current cycle smoothing alpha

/* ============================================================
 * [NEW v6.7] LAYER 11 — SOFTWARE WATCHDOG RESTART
 *
 * lastValidReadingTime is updated on every accepted
 * measurement. If it has not been updated for
 * WATCHDOG_TIMEOUT_MS the device restarts automatically.
 *
 * 5 minutes (300 000 ms) gives the protection logic
 * enough attempts to self-recover before restarting,
 * while still catching hard faults (cable disconnect,
 * sensor power loss, software deadlock) within a
 * reasonable time.
 * ============================================================ */

#define WATCHDOG_TIMEOUT_MS  300000UL   // 5 minutes without valid reading → restart

unsigned long lastValidReadingTime = 0; // millis() of last accepted measurement

/* Sensor reset bookkeeping. */
int  offsetResetCount     = 0;     // total soft resets sent this session
bool offsetRecoveryActive = false; // true while waiting for post-reset stabilization
unsigned long offsetResetTime = 0; // millis() when last soft reset was sent

/* ============================================================
 * WIFI CONNECT
 * ============================================================ */

void connectToWiFi()
{
  Serial.println("\nConnecting to WiFi...");

  diagState = "WIFI_RECONNECT";

  WiFi.begin(ssid, pass);

  int retries = 0;

  while (WiFi.status() != WL_CONNECTED && retries < 20)
  {
    retries++;

    digitalWrite(ledPinO, !digitalRead(ledPinO));

    delay(400);

    Serial.print(".");
  }

  if (WiFi.status() != WL_CONNECTED)
  {
    diagState = "WIFI_LOST";

    Serial.println("\nWiFi FAILED");

    return;
  }

  Serial.println("\nWiFi connected!");

  Serial.print("IP: ");
  Serial.println(WiFi.localIP());

  if (Blynk.connect(8000))
  {
    diagState = "OK";

    Serial.println("[WiFi] Blynk connected");
  }
  else
  {
    diagState = "BLYNK_LOST";

    Serial.println("[WiFi] Blynk connect failed");
  }
}

/* ============================================================
 * READ CO2 PWM
 * ============================================================ */

// Two edges per cycle are captured in the background. The ISR only updates
// fixed-size state; validation and publication remain in the main loop.
static volatile PwmCapture pwmCapture;
static uint32_t pwmConsumedSequence=0;
void IRAM_ATTR onCO2PWMEdge() {
  pwm_capture_edge(&pwmCapture,(uint32_t)micros(),digitalRead(pwmPin)==HIGH);
}
long readCO2PWM()
{
  uint32_t highUs,lowUs,sampleUs,sequence;
  noInterrupts();
  highUs=pwmCapture.sample_high_us; lowUs=pwmCapture.sample_low_us;
  sampleUs=pwmCapture.sample_us; sequence=pwmCapture.sequence;
  interrupts();
  if(sequence==pwmConsumedSequence || (uint32_t)((uint32_t)micros()-sampleUs)>2500000UL) {
    diagState="PWM_INVALID";
    return -1;
  }
  pwmConsumedSequence=sequence;
  int ppm=pwm_capture_ppm(highUs,lowUs);
  if(ppm<0) {
    diagState="PWM_INVALID";
    Serial.println("[CO2] PWM cycle invalid");
    return -1;
  }
  Serial.print("[CO2] TH=");Serial.print(highUs/1000UL);
  Serial.print(" TL=");Serial.print(lowUs/1000UL);
  Serial.print(" PPM=");Serial.println(ppm);
  return ppm;
}

/* ============================================================
 * [NEW v6.8] READ CO2 VIA UART
 * ============================================================
 *
 * Sends the standard MH-Z19 read-CO2 command over
 * SoftwareSerial and parses the 9-byte response.
 *
 * Purpose: cross-check against the PWM reading. If the two
 * values differ by more than the dashboard threshold (default
 * 50 ppm), the Python dashboard shows a warning with the
 * signed delta value next to the CO2 reading.
 *
 * Command — 9 bytes, fixed checksum 0x79:
 *   0xFF 0x01 0x86 0x00 0x00 0x00 0x00 0x00 0x79
 *
 * Response format (9 bytes):
 *   byte[0] = 0xFF        start byte
 *   byte[1] = 0x86        command echo
 *   byte[2] = CO2 high byte
 *   byte[3] = CO2 low byte
 *   byte[4..7] = 0x00     reserved
 *   byte[8]    = checksum
 *
 *   CO2 ppm = (byte[2] << 8) | byte[3]
 *
 * Checksum = ~(byte[1] + ... + byte[7]) + 1
 *   (two's complement of the sum of bytes 1–7)
 *
 * Returns ppm >= 0 on success.
 * Returns -1 on timeout, bad header, or checksum mismatch.
 *
 * KEY BEHAVIOUR WHEN WIRES ARE NOT CONNECTED:
 *   uartSerial.available() never reaches 9 within 150 ms
 *   → returns -1 every cycle → V13 is never written to Blynk
 *   → dashboard reads None → buttons stay gray and disabled.
 *
 * ============================================================ */

long readCO2UART()
{
  /* MH-Z19 read CO2 command */
  byte cmd[9] = {
    0xFF, 0x01, 0x86,
    0x00, 0x00, 0x00, 0x00, 0x00,
    0x79
  };

  /* Flush any stale bytes from receive buffer before sending */
  while (uartSerial.available())
    uartSerial.read();

  /* Send command */
  uartSerial.write(cmd, 9);

  /* Wait up to 150 ms for a full 9-byte response.
   * Typical MH-Z19 response time is < 30 ms.
   * 150 ms is tolerant of SoftwareSerial interrupt jitter. */
  unsigned long waitStart = millis();

  while (uartSerial.available() < 9)
  {
    if ((millis() - waitStart) > 150)
    {
      /* Timeout — wires absent or sensor not responding */
      return -1;
    }
    delay(2);
  }

  /* Read 9 response bytes */
  byte resp[9];
  for (int i = 0; i < 9; i++)
    resp[i] = uartSerial.read();

  /* Validate start byte and command echo */
  if (resp[0] != 0xFF || resp[1] != 0x86)
  {
    Serial.print("[CO2 UART] bad header: 0x");
    Serial.print(resp[0], HEX);
    Serial.print(" 0x");
    Serial.println(resp[1], HEX);
    return -1;
  }

  /* Verify checksum: ~(sum of bytes 1..7) + 1 */
  byte csum = 0;
  for (int i = 1; i <= 7; i++)
    csum += resp[i];
  csum = ~csum + 1;

  if (csum != resp[8])
  {
    Serial.print("[CO2 UART] checksum error: calc=0x");
    Serial.print(csum, HEX);
    Serial.print(" recv=0x");
    Serial.println(resp[8], HEX);
    return -1;
  }

  long ppm = (long)resp[2] * 256 + (long)resp[3];

  if (ppm < 0 || ppm > 5500)
  {
    Serial.print("[CO2 UART] ppm out of range: ");
    Serial.println(ppm);
    return -1;
  }

  Serial.print("[CO2 UART] PPM=");
  Serial.println(ppm);

  return ppm;
}

/* ============================================================
 * [NEW v6.8] SEND ZERO CALIBRATION COMMAND VIA UART
 * ============================================================
 *
 * Sends the MH-Z19 zero-point calibration command.
 * Called from BLYNK_WRITE(V20) after the user confirms the
 * calibration dialog on the Python dashboard.
 *
 * The Python dashboard enforces a confirmation dialog that
 * warns the user to place the sensor in fresh outdoor air
 * (~400 ppm) for at least 20 minutes before confirming.
 * Calibrating indoors permanently corrupts the baseline.
 *
 * The sensor does NOT send a response to this command.
 *
 * Command bytes — fixed checksum 0x78:
 *   0xFF 0x01 0x87 0x00 0x00 0x00 0x00 0x00 0x78
 *
 * Checksum: sum = 0x01+0x87 = 0x88
 *           ~0x88 + 1 = 0x77 + 1 = 0x78  ✓
 *
 * ============================================================ */

void sendZeroCalUART()
{
  byte cmd[9] = {
    0xFF, 0x01, 0x87,
    0x00, 0x00, 0x00, 0x00, 0x00,
    0x78
  };

  uartSerial.write(cmd, 9);

  /* Set transient diagnostic state.
   * Clears on the next valid PWM reading cycle. */
  diagState = "UART_CAL";

  Serial.println("[CAL] Zero calibration command sent via UART");
}

/* ============================================================
 * [NEW v6.8] SET ABC STATE VIA UART
 * ============================================================
 *
 * Enables or disables Automatic Baseline Calibration.
 * Called from BLYNK_WRITE(V21) when the dashboard user
 * clicks the ABC button.
 *
 * abcEnabled is updated inside this function so V21 already
 * reflects the new state on the very next sendUptime() write.
 *
 * The sensor does NOT send a response to these commands.
 *
 * ABC ON  command — checksum 0xE6:
 *   0xFF 0x01 0x79 0xA0 0x00 0x00 0x00 0x00 0xE6
 *   sum = 0x01+0x79+0xA0 = 0x11A → low byte 0x1A
 *   ~0x1A + 1 = 0xE5 + 1 = 0xE6  ✓
 *
 * ABC OFF command — checksum 0x86:
 *   0xFF 0x01 0x79 0x00 0x00 0x00 0x00 0x00 0x86
 *   sum = 0x01+0x79 = 0x7A
 *   ~0x7A + 1 = 0x85 + 1 = 0x86  ✓
 *
 * ============================================================ */

void setABC(bool enable)
{
  if (enable)
  {
    byte on[9] = {
      0xFF, 0x01, 0x79,
      0xA0, 0x00, 0x00, 0x00, 0x00,
      0xE6
    };
    uartSerial.write(on, 9);
  }
  else
  {
    byte off[9] = {
      0xFF, 0x01, 0x79,
      0x00, 0x00, 0x00, 0x00, 0x00,
      0x86
    };
    uartSerial.write(off, 9);
  }

  // This is the command the firmware sent, not a sensor readback.
  abcEnabled = enable;

  Serial.print("[ABC] command sent; sensor state not verified: ");
  Serial.println(enable ? "ENABLED" : "DISABLED");
}

/* ============================================================
 * [NEW v6.8] BLYNK_WRITE(V20) — ZERO CALIBRATION TRIGGER
 * ============================================================
 *
 * Invoked when the dashboard user confirms the zero
 * calibration dialog. Only acts on value == 1; any other
 * value (including Blynk sync-on-connect) is ignored.
 *
 * ============================================================ */

/* ============================================================
 * [NEW v6.13] SEND SOFT RESET COMMAND VIA UART
 * ============================================================
 *
 * Sends the MH-Z19 soft-reset command without cutting power.
 * The device gives no acknowledgment and recovery is not guaranteed.
 *
 * The sensor goes silent for approximately 3-5 seconds after
 * receiving this command, then resumes normal PWM and UART
 * output. During this period readCO2PWM() will return -1
 * (timeout) which is handled gracefully by the existing
 * SENSOR_RECOVERY path.
 *
 * Command bytes — checksum 0x72:
 *   0xFF 0x01 0x8D 0x00 0x00 0x00 0x00 0x00 0x72
 *   sum = 0x01 + 0x8D = 0x8E
 *   ~0x8E + 1 = 0x71 + 1 = 0x72  ok
 *
 * The sensor does NOT send a response to this command.
 *
 * After sending this command the caller also resets all
 * firmware state variables so the protection layers
 * start fresh with clean buffers and counters.
 *
 * ============================================================ */

// Adaptive detector: fixed-size state, once-per-minute processing, no library.
static CO2Health health;
static const unsigned long HEALTH_RESET_WARMUP = 180000UL;
static bool resetComparison = false, resetComparisonStarted = false;
static float resetBefore = 0;
static unsigned long resetCompareStart = 0;
static uint32_t resetCompareSum = 0;
static uint16_t resetCompareCount = 0;
static bool softResetSeenThisBoot = false;
static unsigned long lastSoftResetMs = 0;

// RTC user words 112..115 are reserved for this sketch's restart guards.
// Survives software resets; power removal may erase RTC data.
struct HealthRtc { uint32_t magic, lastSoftEpoch, watchdogMarker, check; };
static HealthRtc healthRtc;
static bool healthRtcAvailable = false;
static CHCheckpoint healthCheckpoint;
static bool healthCheckpointPending=false;
static char healthResumeState='N'; /* N=new/unknown, P=pending, R=restored, F=fresh */
static RestartJournal restartJournal;
static uint32_t bootEventId=0;
static uint8_t bootResetReason=255;
static bool watchdogRestartBlocked=false;
static WatchdogRecovery watchdogRecovery;
static const uint32_t WATCHDOG_MARKER_BIT=0x80000000UL;
static uint16_t blynkDisconnectCount=0;
static bool blynkPreviouslyConnected=false, blynkWasConnected=false;
static const uint32_t HEALTH_RTC_MAGIC = 0x484C5431UL;
// Only one aligned RTC word is updated on stage transitions, never flash.
// The low byte contains the last four bits of packed CO2 history and is preserved.
static uint8_t watchdogLastStage=WB_NONE, watchdogBootStage=WB_NONE;
static uint32_t watchdogTraceMaxUs=0;
static void watchdogTrace(uint8_t stage) {
  if(stage==watchdogLastStage)return;
  uint32_t started=micros(), word=0;
  if(ESP.rtcUserMemoryRead(111,&word,4)) {
    word=wb_encode(word,stage);
    if(ESP.rtcUserMemoryWrite(111,&word,4)) watchdogLastStage=stage;
  }
  uint32_t duration=(uint32_t)(micros()-started);
  if(duration>watchdogTraceMaxUs)watchdogTraceMaxUs=duration;
}
static void watchdogTraceBoot() {
  uint32_t word=0;
  if((bootResetReason==1 || bootResetReason==3) && ESP.rtcUserMemoryRead(111,&word,4)) watchdogBootStage=wb_decode(word);
  Serial.print("[WATCHDOG] last recorded stage: ");Serial.println(wb_name(watchdogBootStage));
  watchdogTrace(WB_BOOT);
}
static uint32_t healthRtcCheck(uint32_t magic, uint32_t lastSoft, uint32_t watchdogMarker) { return magic ^ lastSoft ^ watchdogMarker ^ 0x6C19A5E3UL; }
static bool healthSaveRtc() {
  healthRtc.check=healthRtcCheck(healthRtc.magic,healthRtc.lastSoftEpoch,healthRtc.watchdogMarker);
  healthRtcAvailable=ESP.rtcUserMemoryWrite(112, (uint32_t*)&healthRtc, sizeof(healthRtc));
  return healthRtcAvailable;
}
static void healthLoadRtc() {
  HealthRtc r;
  bool ok=ESP.rtcUserMemoryRead(112,(uint32_t*)&r,sizeof(r));
  if(ok && r.magic==HEALTH_RTC_MAGIC && r.check==healthRtcCheck(r.magic,r.lastSoftEpoch,r.watchdogMarker)) {
    healthRtc=r; healthRtcAvailable=true;
  } else {
    healthRtc.magic=HEALTH_RTC_MAGIC; healthRtc.lastSoftEpoch=0; healthRtc.watchdogMarker=0;
    healthRtcAvailable=healthSaveRtc();
  }
}
static bool healthClockValid() {
  return timeClient.isTimeSet() && (uint32_t)timeClient.getEpochTime() >= CH_MIN_VALID_EPOCH;
}
static bool healthAutoResetAllowed() {
  if (!healthRtcAvailable || !healthClockValid()) return false;
  if (softResetSeenThisBoot && (unsigned long)(millis()-lastSoftResetMs) < CH_COOLDOWN_SECONDS*1000UL) return false;
  return ch_cooldown_allowed((uint32_t)timeClient.getEpochTime(),healthRtc.lastSoftEpoch);
}
static void healthRememberSoftReset() {
  softResetSeenThisBoot=true; lastSoftResetMs=millis();
  if(healthRtcAvailable && healthClockValid()) {
    healthRtc.lastSoftEpoch=(uint32_t)timeClient.getEpochTime();
    if(!healthSaveRtc()) Serial.println("[HEALTH] RTC write failed; automatic reset disabled");
  }
}

static uint32_t healthUtcEpoch() {
  if(!healthClockValid()) return 0;
  uint32_t local=(uint32_t)timeClient.getEpochTime();
  return local>(uint32_t)NTP_LOCAL_OFFSET_SECONDS?local-(uint32_t)NTP_LOCAL_OFFSET_SECONDS:0;
}
static bool restartJournalSave() {
  restartJournal.checksum=rj_checksum(&restartJournal);
  return ESP.rtcUserMemoryWrite(116,(uint32_t*)&restartJournal,sizeof(restartJournal));
}
static uint32_t restartEventId() {
  uint32_t id=ESP.random() ^ ESP.getCycleCount() ^ (restartJournal.sequence*0x9E3779B9UL);
  bool duplicate;
  do {duplicate=(id==0);for(unsigned i=0;i<RJ_COUNT;++i)if(restartJournal.events[i].id==id)duplicate=true;if(duplicate)++id;} while(duplicate);
  return id;
}
static uint32_t restartRecord(uint32_t code) {
  uint32_t id=restartEventId();
  rj_append(&restartJournal,id,healthUtcEpoch(),code);
  if(!restartJournalSave()) Serial.println("[RESTART] journal write failed; event remains in RAM only");
  Serial.print("[RESTART] event code=");Serial.print(code);Serial.print(" id=");Serial.println(id,HEX);
  return id;
}
static void restartJournalBegin() {
  if(!ESP.rtcUserMemoryRead(116,(uint32_t*)&restartJournal,sizeof(restartJournal)) || !rj_valid(&restartJournal)) rj_init(&restartJournal);
  watchdogRestartBlocked=healthRtcAvailable && (healthRtc.watchdogMarker & WATCHDOG_MARKER_BIT);
  uint32_t pending=watchdogRestartBlocked?healthRtc.watchdogMarker:0;
  bool confirmed=false;
  if(pending) {
    for(unsigned i=0;i<RJ_COUNT;++i) if(restartJournal.events[i].id==pending && restartJournal.events[i].code==RJ_WATCHDOG_REQUEST) {
      uint32_t when=restartJournal.events[i].epoch;
      uint32_t confirmation=bootResetReason==4?RJ_WATCHDOG_CONFIRMED:
        (bootResetReason<=6?RJ_RECOVERY_BOOT_BASE+bootResetReason:RJ_RECOVERY_BOOT_UNKNOWN);
      confirmed=rj_update(&restartJournal,pending,when,confirmation);
      if(confirmed){bootEventId=pending;restartJournalSave();}
      break;
    }
  }
  if(!confirmed) bootEventId=restartRecord((uint32_t)bootResetReason);
}
static void restartJournalTimeBoot() {
  uint32_t utc=healthUtcEpoch();if(!utc)return;
  for(unsigned i=0;i<RJ_COUNT;++i) if(restartJournal.events[i].id==bootEventId && restartJournal.events[i].epoch==0) {
    uint32_t uptime=(uint32_t)(millis()/1000UL);if(utc<=uptime)return;
    restartJournal.events[i].epoch=utc-uptime;
    restartJournalSave();return;
  }
}
static void restartJournalPublish() {
  if(!Blynk.connected()) return;
  char payload[120];
  int used=snprintf(payload,sizeof(payload),"RJ1,%08lx,%u,%c",(unsigned long)bootEventId,(unsigned)blynkDisconnectCount,healthResumeState);
  if(used<0 || (size_t)used>=sizeof(payload))return;
  for(unsigned i=0;i<RJ_COUNT;++i) {
    const RestartEvent &e=restartJournal.events[i];if(!e.id)continue;
    int n=snprintf(payload+used,sizeof(payload)-(size_t)used,"|%08lx,%lu,%lu",(unsigned long)e.id,(unsigned long)e.code,(unsigned long)e.epoch);
    if(n<0 || (size_t)n>=sizeof(payload)-(size_t)used) return;
    used+=n;
  }
  Blynk.virtualWrite(24,payload);
}
static void healthCheckpointInvalidate() {
  uint32_t zero=0;healthCheckpointPending=false;healthResumeState='F';
  if(!ESP.rtcUserMemoryWrite(32,&zero,sizeof(zero))) Serial.println("[HEALTH] checkpoint invalidation failed");
}
static void healthCheckpointBegin() {
  healthCheckpointPending=(bootResetReason>=1 && bootResetReason<=4) &&
    ESP.rtcUserMemoryRead(32,(uint32_t*)&healthCheckpoint,sizeof(healthCheckpoint)) &&
    healthCheckpoint.magic==CH_CHECKPOINT_MAGIC && healthCheckpoint.count>0 &&
    healthCheckpoint.count<=CH_HISTORY && healthCheckpoint.checksum==ch_checkpoint_checksum(&healthCheckpoint);
  healthResumeState=healthCheckpointPending?'P':'F';
}
static void healthCheckpointTryRestore(unsigned long now,int uart,int pwm) {
  if(!healthCheckpointPending || uart<250 || uart>5500 || pwm<0 || pwm>5500)return;
  // Give NTP one retry while keeping the main sensor and networking loop live.
  // Without a trustworthy clock, never treat old samples as current.
  if(!healthClockValid() && now<75000UL)return;
  healthCheckpointPending=false;
  bool restored=healthRtcAvailable && healthClockValid() && ch_checkpoint_restore(&health,&healthCheckpoint,
    (uint32_t)timeClient.getEpochTime(),(uint32_t)now,uart,pwm,healthRtc.lastSoftEpoch);
  healthResumeState=restored?'R':'F';
  Serial.print("[HEALTH] checkpoint ");Serial.print(restored?"restored; samples=":"not restored; fresh learning; samples=");Serial.println(health.count);
}
static void healthCheckpointSave() {
  if(!healthClockValid() || !healthRtcAvailable || !health.count)return;
  ch_checkpoint_pack(&healthCheckpoint,&health,(uint32_t)timeClient.getEpochTime());
  uint32_t traceWord=0;
  if(ESP.rtcUserMemoryRead(111,&traceWord,4) && wb_decode(traceWord)!=WB_NONE) {
    healthCheckpoint.packed[293]=(uint8_t)(traceWord>>8);
    healthCheckpoint.packed[294]=(uint8_t)(traceWord>>16);
    healthCheckpoint.packed[295]=(uint8_t)(traceWord>>24);
  }
  if(!ESP.rtcUserMemoryWrite(32,(uint32_t*)&healthCheckpoint,sizeof(healthCheckpoint))) Serial.println("[HEALTH] checkpoint write failed");
}

void sendSoftResetUART(uint32_t eventCode)
{
  // Snapshot before manual reset; compare only after warm-up and fresh samples.
  resetBefore = lastUartPPM >= 0 ? (float)lastUartPPM : (firstStepDone ? smoothPPM : -1);
  resetComparison = resetBefore >= 0;
  resetComparisonStarted = false; resetCompareStart = 0; resetCompareSum = 0; resetCompareCount = 0;
  healthCheckpointInvalidate();
  ch_init(&health);
  healthRememberSoftReset();
  watchdog_recovery_clear(&watchdogRecovery);
  byte cmd[9] = {
    0xFF, 0x01, 0x8D,
    0x00, 0x00, 0x00, 0x00, 0x00,
    0x72
  };

  /* Flush any stale bytes before sending */
  while (uartSerial.available())
    uartSerial.read();

  uartSerial.write(cmd, 9);
  restartRecord(eventCode);

  offsetResetCount++;
  offsetResetTime      = millis();
  offsetRecoveryActive = true;

  diagState = "OFFSET_RECOVERY";

  Serial.print("[OFFSET] soft reset sent (reset #");
  Serial.print(offsetResetCount);
  Serial.println(")");

  /* --------------------------------------------------------
   * Reset all firmware state variables so the protection
   * layers start fresh after the sensor recovers.
   * This mirrors what a device restart achieves for the
   * firmware side, without actually rebooting the ESP.
   * -------------------------------------------------------- */

  smoothPPM                   = 400.0f;
  lastValidPPM                = 400.0f;
  ppm5                        = 400.0f;
  firstStepDone               = false;
  hadRecentInvalidMeasurement = false;
  rateRejectCounter           = 0;
  controlledRecoveryActive    = false;
  consecutiveFaults           = 0;
  consecutiveGood             = 0;
  faultLatched                = false;
  medianConsensusCount        = 0;
  sensorStuck                 = false;
  stuckCounter                = 0;
  prevRawForStuck             = -1;
  lastComputedMedian          = -1;
  medianReady                 = false;
  medianFillCount             = 0;
  medianIdx                   = 0;
  trendInitialized            = false;
  lrCoef[0]                   = 0;
  lrCoef[1]                   = 0;

  /* Re-initialize median buffer to safe baseline */
  for (int i = 0; i < MEDIAN_WINDOW; i++)
    medianBuffer[i] = 400;

  /* Reset watchdog so it does not fire during recovery */
  lastValidReadingTime = millis();

  Serial.println("[OFFSET] firmware state reset for clean recovery");
}

static const char *healthStateName(CHState state) {
  switch (state) {
    case CH_LEARNING: return "LEARN";
    case CH_NORMAL: return "NORMAL";
    case CH_SUSPECT: return "SUSPECT";
    case CH_CONFIRMED: return "CONFIRMED";
    default: return "UNKNOWN";
  }
}
static const char *healthAdvisoryName(const CO2Health &s) {
  if(s.count<30) return "LEARN";
  if(s.advisory_suspect) return "SUSPECT";
  if(s.advisory_tracking) return "WATCH";
  return "IDLE";
}
// Evaluate raw UART/PWM data before smoothing. Both outputs come from one sensor;
// agreement checks the paths, not the truth of the concentration.
void checkOffsetFault(long pwmRaw, long uartPPM, float temperature, float relativeHumidity) {
  unsigned long now=millis();
  if(resetComparison && uartPPM>=0 && pwmRaw>=0) {
    if(!resetComparisonStarted) { resetComparisonStarted=true; resetCompareStart=now; }
    resetCompareSum+=(uint32_t)uartPPM;
    if(resetCompareCount<65535) ++resetCompareCount;
    if((unsigned long)(now-resetCompareStart)>=300000UL) {
      Serial.print("[HEALTH] reset comparison pre="); Serial.print(resetBefore,1);
      if(resetCompareCount>=30) { Serial.print(" post_mean="); Serial.print((float)resetCompareSum/resetCompareCount,1); }
      else Serial.print(" insufficient valid samples");
      Serial.println("; change is not proof of sensor accuracy");
      resetComparison=false;
    }
  }
  bool envValid=!isnan(temperature)&&!isnan(relativeHumidity);
  healthCheckpointTryRestore(now,(int)uartPPM,(int)pwmRaw);
  if(healthCheckpointPending) return;
  unsigned long started=micros();
  bool sampled=ch_observe(&health,(uint32_t)now,(int)uartPPM,(int)pwmRaw,temperature,relativeHumidity,envValid);
  unsigned long computeUs=(unsigned long)(micros()-started);
  if(!sampled) return;
  unsigned long checkpointStarted=micros();
  healthCheckpointSave();
  unsigned long checkpointUs=(unsigned long)(micros()-checkpointStarted);
  Serial.print("[HEALTH] state="); Serial.print((int)health.state);
  Serial.print(" samples="); Serial.print(health.count);
  Serial.print(" baseline="); Serial.print(health.pre_step,1);
  Serial.print(" step="); Serial.print(health.step_size,1);
  Serial.print(" noise="); Serial.print(health.noise,1);
  Serial.print(" range30="); Serial.print(health.range30,1);
  Serial.print(" auto_min_ppm="); Serial.print(CH_AUTO_RESET_MIN_PPM,0);
  Serial.print(" env_support="); Serial.print(health.support);
  Serial.print(" advisory="); Serial.print(healthAdvisoryName(health));
  Serial.print(" advisory_range30="); Serial.print(health.advisory_range30,1);
  Serial.print(" advisory_trend30="); Serial.print(health.advisory_trend30,1);
  Serial.print(" advisory_quiet_min="); Serial.print(health.advisory_quiet?(unsigned long)(now-health.advisory_quiet_ms)/60000UL:0UL);
  Serial.print(" advisory_env="); Serial.print(health.advisory_env);
  Serial.print(" evaluate_us="); Serial.print(computeUs);
  Serial.print(" checkpoint_us="); Serial.print(checkpointUs);
  Serial.print(" free_heap="); Serial.println(ESP.getFreeHeap());
  if(!health.ready) return;
  if(!healthAutoResetAllowed()) {
    Serial.println("[HEALTH] confirmed pattern; reset inhibited by clock/RTC/cooldown");
    return;
  }
  // Persist the guard BEFORE commanding reset; never reset if storage fails.
  healthRtc.lastSoftEpoch=(uint32_t)timeClient.getEpochTime();
  if(!healthSaveRtc()) { Serial.println("[HEALTH] reset inhibited: RTC write failed"); return; }
  Serial.print("[HEALTH] automatic soft reset: step="); Serial.print(health.step_size,1);
  Serial.print(" baseline="); Serial.print(health.pre_step,1);
  Serial.print(" age_minutes="); Serial.print((unsigned long)(now-health.candidate_ms)/60000UL);
  Serial.print(" quiet_minutes="); Serial.println((unsigned long)(now-health.quiet_ms)/60000UL);
  sendSoftResetUART(RJ_SENSOR_AUTOMATIC);
}

BLYNK_WRITE(V20)
{
  int val = param.asInt();

  if (val == 1)
  {
    Serial.println("[BLYNK] V20: zero calibration requested by dashboard");
    sendZeroCalUART();
  }
}

/* ============================================================
 * [NEW v6.8] BLYNK_WRITE(V21) — ABC ENABLE / DISABLE
 * ============================================================
 *
 * Invoked when the dashboard user clicks the ABC button.
 *
 *   value 1  →  enable  ABC
 *   value 0  →  disable ABC
 *
 * V21 is also written every sendUptime() cycle with the
 * current abcEnabled value so the dashboard button stays
 * correct after any device restart or Blynk reconnect.
 *
 * ============================================================ */

BLYNK_WRITE(V21)
{
  int val = param.asInt();

  if (val == 1)
  {
    Serial.println("[BLYNK] V21: ABC enable requested by dashboard");
    setABC(true);
  }
  else if (val == 0)
  {
    Serial.println("[BLYNK] V21: ABC disable requested by dashboard");
    setABC(false);
  }
}

/* ============================================================
 * [NEW v6.14] BLYNK_WRITE(V22) — MANUAL SENSOR SOFT RESET
 * ============================================================
 *
 * Invoked when the dashboard user clicks the Manual Reset
 * button and confirms the action dialog.
 *
 * Calls sendSoftResetUART() which:
 *   - Sends the MH-Z19 soft-reset UART command
 *     (0xFF 0x01 0x8D 0x00 0x00 0x00 0x00 0x00 0x72)
 *   - Resets all firmware state variables (smoother,
 *     median buffer, stuck counter, fault latch) so
 *     protection layers start fresh after recovery
 *   - Sets diagState to "OFFSET_RECOVERY"
 *
 * Only acts on value == 1; any other value (including
 * Blynk sync-on-connect) is ignored to prevent
 * accidental resets on reconnect.
 *
 * After triggering, writes 0 back to V22 so the button
 * does not stay latched at 1 and re-trigger on next
 * Blynk sync. The reset is a momentary trigger, not
 * a toggle.
 *
 * The manual reset is independent of automatic LAYER 12
 * offset fault detection — allows user to force a reset
 * at any time without waiting for the detection threshold.
 *
 * ============================================================ */

BLYNK_WRITE(V22)
{
  int val = param.asInt();

  if (val == 1)
  {
    Serial.println("[BLYNK] V22: manual sensor soft reset requested by dashboard");

    sendSoftResetUART(RJ_SENSOR_MANUAL);

    /* Write 0 back to V22 so the button does not stay
     * latched at 1 and accidentally re-trigger on the
     * next Blynk sync. The dashboard button is a
     * momentary trigger, not a toggle. */
    Blynk.virtualWrite(22, 0);
  }
}

void updateDailyMinimum(float ppm)
{
  if (ppm < dailyMinPPM)
  {
    dailyMinPPM = ppm;
  }

  if ((millis() - lastDailyReset) > 86400000UL)
  {
    Serial.println("[BASELINE] daily reset");

    dailyMinPPM = ppm;

    lastDailyReset = millis();
  }
}

/* ============================================================
 * ARRAY UPDATE
 * ============================================================ */

void updateArray()
{
  if (!trendInitialized) {
    uint32_t now=millis();
    for (int i=0; i<arrayLen; ++i) { ppmArray[i]=smoothPPM; timeArray[i]=now; }
    trendInitialized=true;
    return;
  }
  for (int i = 0; i < arrayLen - 1; i++)
  {
    ppmArray[i]  = ppmArray[i + 1];
    timeArray[i] = timeArray[i + 1];
  }

  ppmArray[4]  = smoothPPM;
  timeArray[4] = millis();
}

/* ============================================================
 * LINEAR REGRESSION
 * ============================================================ */

void simpLinReg(uint32_t* x, float* y, float* lrCoef, int n)
{
  float sum_x  = 0;
  float sum_y  = 0;
  float sum_xy = 0;
  float sum_xx = 0;

  for (int i = 0; i < n; i++)
  {
    // Relative timestamps avoid float precision loss after hours of uptime.
    float relativeX = (float)(int32_t)(x[i] - x[n-1]);
    sum_x  += relativeX;
    sum_y  += y[i];
    sum_xy += relativeX * y[i];
    sum_xx += relativeX * relativeX;
  }

  float denom = (n * sum_xx - sum_x * sum_x);

  if (denom == 0)
  {
    lrCoef[0] = 0;
    lrCoef[1] = 0;

    return;
  }

  lrCoef[0] =
      (n * sum_xy - sum_x * sum_y) / denom;

  lrCoef[1] =
      (sum_y / n) -
      (lrCoef[0] * sum_x / n);
}

/* ============================================================
 * [NEW v6.7] ADD SAMPLE TO MEDIAN BUFFER
 *
 * Inserts rawPPM into the circular buffer. Once
 * MEDIAN_WINDOW samples have been collected the median
 * is available for use (medianReady = true).
 *
 * Only valid (>= 0) samples are inserted. This means
 * the buffer always contains real sensor readings and
 * is never polluted by pulseIn timeouts or cycle errors.
 * ============================================================ */

void addToMedianBuffer(long rawPPM)
{
  medianBuffer[medianIdx] = rawPPM;

  medianIdx = (medianIdx + 1) % MEDIAN_WINDOW;

  if (!medianReady)
  {
    medianFillCount++;

    if (medianFillCount >= MEDIAN_WINDOW)
    {
      medianReady = true;

      Serial.println("[MEDIAN] buffer ready");
    }
  }
}

/* ============================================================
 * [NEW v6.7] COMPUTE MEDIAN OF BUFFER
 *
 * Copies the buffer, sorts it with insertion sort
 * (efficient for small N), and returns the middle value.
 *
 * Insertion sort is used rather than stdlib qsort to
 * avoid heap allocation and to keep the code simple
 * and deterministic for a small fixed array.
 * ============================================================ */

long computeMedian()
{
  long sorted[MEDIAN_WINDOW];

  for (int i = 0; i < MEDIAN_WINDOW; i++)
    sorted[i] = medianBuffer[i];

  /* insertion sort */
  for (int i = 1; i < MEDIAN_WINDOW; i++)
  {
    long key = sorted[i];
    int  j   = i - 1;

    while (j >= 0 && sorted[j] > key)
    {
      sorted[j + 1] = sorted[j];
      j--;
    }

    sorted[j + 1] = key;
  }

  return sorted[MEDIAN_WINDOW / 2];
}

/* ============================================================
 * [NEW v6.7] GET ADAPTIVE RATE-OF-CHANGE LIMIT
 *
 * Returns the maximum allowed ppm change per cycle
 * based on current operating context.
 *
 * See LAYER 10 comment block at top of file for the
 * full context-to-limit mapping table.
 * ============================================================ */

float getAdaptiveRateLimit()
{
  /* Wider during boot: sensor is still warming up */
  if (!firstStepDone)
    return 700.0f;

  /* Wider in the legacy ABC window only if firmware currently assumes ABC on. */
  unsigned long uptimeHours = millis() / 3600000UL;
  if (abcEnabled && uptimeHours >= 20 && uptimeHours <= 28)
    return 800.0f;

  /* Wider when strong downward trend detected:
   * active ventilation can drop CO2 faster than usual */
  if (lrCoef[0] < -0.01f)
    return 700.0f;

  /* Conservative after fault recovery:
   * do not immediately trust large jumps */
  if (faultLatched)
    return 400.0f;

  /* Normal steady-state operation */
  return 500.0f;
}

/* ============================================================
 * [NEW v6.7] GET ADAPTIVE SMOOTHING ALPHA
 *
 * Returns the EMA alpha coefficient based on the absolute
 * difference between the current ppm5 and smoothPPM.
 *
 * Larger delta → larger alpha → faster convergence.
 * Smaller delta → smaller alpha → more noise rejection.
 *
 * This replaces the fixed 0.7/0.3 split that required
 * 17–18 cycles to converge after a real step change.
 * With adaptive alpha a real change (e.g. 395→750 ppm)
 * converges in approximately 5–7 cycles instead.
 *
 * IMPORTANT: this function is ONLY called on the normal
 * valid-measurement path. The conservative override alphas
 * for controlledRecoveryActive (0.10) and faultLatched
 * (0.05) are applied directly in sendUptime() and take
 * precedence over this function.
 *
 * The delta threshold values were chosen to match
 * typical MH-Z19 indoor operating ranges:
 *
 *   20 ppm  → sensor noise floor / micro-fluctuation
 *   50 ppm  → small real change (1–2 people entering)
 *   200 ppm → significant change (window opened/closed)
 * ============================================================ */

float getAdaptiveAlpha(float delta)
{
  if (delta > 200.0f) return 0.75f;   // large confirmed change: fast tracking
  if (delta > 50.0f)  return 0.55f;   // moderate change: balanced
  if (delta > 20.0f)  return 0.40f;   // small real change: moderate
  return 0.25f;                        // noise floor: heavy smoothing
}

/* ============================================================
 * SENSOR UPDATE LOOP
 * ============================================================ */

void sendTelemetryHeartbeat()
{
  // The timer is scheduled every second but sensor reads can delay callbacks.
  // Use elapsed uptime instead of counting callbacks that may be skipped.
  telemetryHeartbeat = millis()/1000UL;

  if (Blynk.connected())
  {
    Blynk.virtualWrite(23, telemetryHeartbeat);
  }
}


// Small helpers retain the original cycle order and state transitions.
static void serviceNetworkAndJournal()
{
  watchdogTrace(WB_NETWORK);
  bool connectedBeforeRetry=WiFi.status()==WL_CONNECTED && Blynk.connected();
  if(blynkPreviouslyConnected && blynkWasConnected && !connectedBeforeRetry) {
    if(blynkDisconnectCount<65535) ++blynkDisconnectCount;
    blynkWasConnected=false;
    Serial.println("[NETWORK] Blynk connection lost; reconnecting without restarting");
  }
  // Retry without blocking sensor processing for seconds on every cycle.
  static unsigned long lastNetworkAttempt=0;
  static bool attemptedNetwork=false;
  bool retryDue=!attemptedNetwork || (unsigned long)(millis()-lastNetworkAttempt)>=30000UL;
  if(WiFi.status()!=WL_CONNECTED) {
    diagState="WIFI_LOST";
    if(retryDue) { attemptedNetwork=true; lastNetworkAttempt=millis(); WiFi.begin(ssid,pass); }
  } else if(!Blynk.connected()) {
    diagState="BLYNK_LOST";
    if(retryDue) { attemptedNetwork=true; lastNetworkAttempt=millis(); if(Blynk.connect(250)) diagState="OK_RECOVERED"; }
  }

  // Avoid a one-second NTP timeout on every five-second cycle if NTP is down.
  static unsigned long lastNtpAttempt=0;
  static bool attemptedNtp=false;
  if(WiFi.status()==WL_CONNECTED && (!attemptedNtp || (unsigned long)(millis()-lastNtpAttempt)>=60000UL)) {
    attemptedNtp=true; lastNtpAttempt=millis(); watchdogTrace(WB_NTP); timeClient.update(); watchdogTrace(WB_NETWORK);
  }
  bool nowConnected=WiFi.status()==WL_CONNECTED && Blynk.connected();
  if(nowConnected) {
    if(blynkPreviouslyConnected && !blynkWasConnected) Serial.println("[NETWORK] Blynk reconnected");
    blynkPreviouslyConnected=true;
  }
  blynkWasConnected=nowConnected;
  restartJournalTimeBoot();
  watchdogTrace(WB_PUBLISH);
  restartJournalPublish();
  // V25 is diagnostic only; boot ID prevents confusing a cached stage with a later boot.
  static unsigned long lastTracePublish=0; static bool tracePublished=false;
  if(nowConnected && (!tracePublished || (unsigned long)(millis()-lastTracePublish)>=30000UL)) {
    char trace[32];snprintf(trace,sizeof(trace),"WD1,%08lx,%u",(unsigned long)bootEventId,(unsigned)watchdogBootStage);
    Blynk.virtualWrite(25,trace);lastTracePublish=millis();tracePublished=true;
  }

}

static bool sensorWarmupInProgress()
{
  if (offsetRecoveryActive) {
    if ((unsigned long)(millis() - offsetResetTime) < HEALTH_RESET_WARMUP) {
      // Do not publish reset defaults as measurements; server retains last value.
      if(envHasReading) { Blynk.virtualWrite(10,smoothTemp); Blynk.virtualWrite(11,smoothHum); }
      Blynk.virtualWrite(13,"N/A");
      Blynk.virtualWrite(21,abcEnabled ? 1 : 0);
      const bool envOk=sensor_fresh(envHasReading,(uint32_t)millis(),envLastValidMs,ENV_FRESHNESS_MS);
      Blynk.virtualWrite(VirtualPinMSG,envOk?"Sensor warming up [OFFSET_RECOVERY]":"Sensor warming up [OFFSET_RECOVERY] [DHT_STALE]");
      watchdogTrace(WB_IDLE);
      return true;
    }
    offsetRecoveryActive = false;
    lastValidReadingTime = millis();
    Serial.println("[HEALTH] provisional post-reset warm-up complete");
  }

  return false;
}

static void readEnvironment()
{
  watchdogTrace(WB_ENVIRONMENT);
  h = dht.readHumidity();
  t = dht.readTemperature();

  if (!isnan(h) && !isnan(t))
  {
    envHasReading=true; envLastValidMs=(uint32_t)millis();
    if (firstStepDone)
    {
      smoothHum  = smoothHum  * 0.7f + h * 0.3f;
      smoothTemp = smoothTemp * 0.7f + t * 0.3f;
    }
    else
    {
      smoothHum  = h;
      smoothTemp = t;
    }
  }

}

static void serviceReadingWatchdog(bool validMeasurement)
{
  /* --------------------------------------------------------
   * [NEW v6.7] LAYER 11 — Software watchdog check.
   *
   * If no valid reading has been accepted for more than
   * WATCHDOG_TIMEOUT_MS, a guarded ESP restart is requested.
   * The setup initializes the watchdog clock, giving the sensor a full
   * five-minute startup grace period. RTC guards prevent restart loops.
   * -------------------------------------------------------- */
  if(watchdogRestartBlocked) {
    if(watchdog_recovery_ready(&watchdogRecovery,(uint32_t)millis(),validMeasurement)) {
        uint32_t previous=healthRtc.watchdogMarker;healthRtc.watchdogMarker=0;
        if(healthSaveRtc()){watchdogRestartBlocked=false;watchdog_recovery_clear(&watchdogRecovery);Serial.println("[WATCHDOG] rearmed after 30 minutes of accepted readings");}
        else healthRtc.watchdogMarker=previous;
    }
  }
  static bool watchdogBlockedReported=false;
  if (watchdog_timed_out((uint32_t)millis(),(uint32_t)lastValidReadingTime,WATCHDOG_TIMEOUT_MS))
  {
    diagState = "WATCHDOG_BLOCKED";
    if(!watchdogRestartBlocked && healthRtcAvailable) {
      uint32_t marker=(restartEventId()&~WATCHDOG_MARKER_BIT)|WATCHDOG_MARKER_BIT;
      for(unsigned i=0;i<RJ_COUNT;++i)if(restartJournal.events[i].id==marker)marker^=0x10000UL;
      healthRtc.watchdogMarker=marker;
      if(healthSaveRtc()) {
        rj_append(&restartJournal,marker,healthUtcEpoch(),RJ_WATCHDOG_REQUEST);
        if(restartJournalSave()) {
          restartJournalPublish();
          Serial.println("[WATCHDOG] 5 minutes without accepted readings; guarded ESP restart requested");
          Serial.flush();delay(200);ESP.restart();
        } else {
          rj_update(&restartJournal,marker,healthUtcEpoch(),RJ_WATCHDOG_INHIBITED);
          Serial.println("[WATCHDOG] restart inhibited: event journal unavailable");
        }
      } else Serial.println("[WATCHDOG] restart inhibited: RTC guard unavailable");
      watchdogRestartBlocked=true;
    }
    if(!watchdogBlockedReported){Serial.println("[WATCHDOG] additional restarts blocked until 30 minutes of accepted readings");watchdogBlockedReported=true;}
  } else watchdogBlockedReported=false;

}

static void updateIndicatorsAndAirMessage()
{
  if (smoothPPM <= 1000)
  {
    digitalWrite(ledPinG, HIGH);
    digitalWrite(ledPinO, LOW);
    digitalWrite(ledPinR, LOW);
  }
  else if (smoothPPM <= 1500)
  {
    digitalWrite(ledPinG, LOW);
    digitalWrite(ledPinO, HIGH);
    digitalWrite(ledPinR, LOW);
  }
  else
  {
    digitalWrite(ledPinG, LOW);
    digitalWrite(ledPinO, LOW);
    digitalWrite(ledPinR, HIGH);
  }

  if (abs(lrCoef[0]) < 0.000005)
  {
    userMsg =
      (smoothPPM < 1000) ? "Vzduch je dobry." :
      (smoothPPM < 1500) ? "Zacni vetrat." :
                           "Kriticka kvalita!";
  }
  else if (lrCoef[0] > 0)
  {
    userMsg =
      (smoothPPM < 1000) ? "Vzduch sa zhorsuje." :
      (smoothPPM < 1500) ? "Zacni vetrat." :
                           "Vetraj ihned!";
  }
  else
  {
    userMsg =
      (smoothPPM < 1000) ? "Vzduch je dobry." :
      (smoothPPM < 1500) ? "Kvalita sa zlepsuje." :
                           "Pokracuj vo vetrani.";
  }

}

static void publishPrimaryMeasurements()
{
  if(envHasReading) {
    Blynk.virtualWrite(10, smoothTemp);
    Blynk.virtualWrite(11, smoothHum);
  }
  // Never publish the 400 ppm initializer if PWM has not produced a valid value.
  if (firstStepDone && co2Fresh) Blynk.virtualWrite(12, smoothPPM);

  /* --------------------------------------------------------
   * [NEW v6.12] WIFI RSSI — signal strength in dBm.
   *
   * Written every cycle so the dashboard can display
   * live signal strength and quality.
   * WiFi.RSSI() returns a negative dBm value while
   * connected; 0 or positive values indicate no reading.
   * -------------------------------------------------------- */

  Blynk.virtualWrite(14, WiFi.RSSI());

}

static void printCycleDiagnostics()
{
  /* ============================================================
   * SERIAL DIAGNOSTICS
   * Extended in v6.7 with new protection layer fields.
   * ============================================================ */

  Serial.println();
  Serial.println("===================================");

  Serial.print("FW   : ");
  Serial.println(FIRMWARE_VERSION);

  Serial.print("TEMP : ");
  Serial.println(smoothTemp);

  Serial.print("HUM  : ");
  Serial.println(smoothHum);

  Serial.print("RAW  : ");
  Serial.println(ppm5);

  Serial.print("SMTH : ");
  Serial.println(smoothPPM);

  Serial.print("LAST : ");
  Serial.println(lastValidPPM);

  Serial.print("DMIN : ");
  Serial.println(dailyMinPPM);

  Serial.print("DIAG : ");
  Serial.println(diagState);

  /* [NEW v6.7] Extended diagnostic fields */

  Serial.print("ALPH : ");           // current adaptive smoothing alpha
  Serial.println(adaptiveAlpha, 2);

  Serial.print("RLIM : ");           // current adaptive rate-of-change limit (ppm)
  Serial.println(adaptiveRateLimit, 0);

  Serial.print("MEDY : ");           // median buffer ready (1/0)
  Serial.println(medianReady ? 1 : 0);

  Serial.print("MEDN : ");           // last computed median value
  Serial.println(lastComputedMedian);

  Serial.print("MEDC : ");           // median consensus counter
  Serial.println(medianConsensusCount);

  Serial.print("STCK : ");           // stuck sensor counter / flag
  Serial.print(stuckCounter);
  Serial.print(" / ");
  Serial.println(sensorStuck ? "STUCK" : "OK");

  Serial.print("FLTC : ");           // consecutive faults / latched
  Serial.print(consecutiveFaults);
  Serial.print(" / ");
  Serial.println(faultLatched ? "LATCHED" : "OK");

  Serial.print("TFLT : ");           // total lifetime fault count
  Serial.println(totalFaultCount);

  Serial.print("TMRJ : ");           // total lifetime median-reject count
  Serial.println(totalMedianRejectCount);

  Serial.print("WDGT : ");           // watchdog: seconds since last valid reading
  if (firstStepDone)
  {
    Serial.print((millis() - lastValidReadingTime) / 1000UL);
    Serial.print("s / ");
    Serial.print(WATCHDOG_TIMEOUT_MS / 1000UL);
    Serial.println("s limit");
  }
  else
  {
    Serial.println("not started");
  }

  Serial.print("RATE : ");           // rate-reject consecutive counter
  Serial.println(rateRejectCounter);

  /* [NEW v6.8] UART cross-check and ABC state */

  Serial.print("UART : ");           // last UART CO2 reading in ppm
  if (lastUartPPM >= 0)
  {
    Serial.print(lastUartPPM);
    Serial.print(" ppm  (delta vs PWM: ");
    Serial.print(lastUartPPM - (long)smoothPPM);
    Serial.println(")");
  }
  else
  {
    Serial.println("-1  (not wired or read failed this cycle)");
  }

  Serial.print("UABC : ");           // ABC enable state
  Serial.println(abcEnabled ? "ON" : "OFF");

  /* [NEW v6.13] Offset fault diagnostic fields */

  Serial.print("OFST : automatic detector enabled; ");
  Serial.print(offsetResetCount);
  Serial.print(" resets");
  if (offsetRecoveryActive)
    Serial.print(" [RECOVERING]");
  Serial.println();

  Serial.println("===================================");

  if (counterLoos < 10)
    counterLoos++;

  static unsigned long lastTraceStats=0;
  if((unsigned long)(millis()-lastTraceStats)>=60000UL) {
    Serial.print("[WATCHDOG] max RTC trace transition us=");Serial.println(watchdogTraceMaxUs);
    lastTraceStats=millis();watchdogTraceMaxUs=0;
  }
}

static void trackPWMQuality(long rawPPM)
{
  /* --------------------------------------------------------
   * [NEW v6.7] LAYER 7 — Add raw reading to median buffer.
   *
   * We add the sample BEFORE the hard clamp and rate checks
   * so the median buffer accumulates raw sensor output.
   * The median itself is then checked against plausibility
   * limits below. This allows the median to build consensus
   * even while individual samples are being rate-rejected,
   * enabling the consensus override for real large changes.
   * -------------------------------------------------------- */
  if (rawPPM >= 0)
  {
    addToMedianBuffer(rawPPM);
  }

  // Exact flatline is diagnostic only; valid readings still feed the watchdog.
  if (rawPPM >= 0)
  {
    /* [v6.9 FIX 5] Only run stuck detection above the low-CO2 guard */
    bool stuckDetectionEnabled = (smoothPPM >= STUCK_LOW_CO2_THRESHOLD);

    if (stuckDetectionEnabled && rawPPM == prevRawForStuck)
    {
      if (stuckCounter == 0) stuckSince = millis();
      if (stuckCounter < STUCK_THRESHOLD) stuckCounter++;

      if ((unsigned long)(millis() - stuckSince) >= STUCK_MIN_DURATION_MS && !sensorStuck)
      {
        sensorStuck        = true;

        diagState = "SENSOR_STUCK";

        Serial.print("[STUCK] possible flatline at ");
        Serial.print(rawPPM);
        Serial.print(" ppm for ");
        Serial.print(stuckCounter);
        Serial.println(" cycles");
      }
    }
    else
    {
      /* Value changed (or detection suppressed below threshold):
       * sensor is alive, clear stuck flag */
      if (sensorStuck)
      {
        sensorStuck        = false;
        stuckCounter       = 0;

        Serial.println("[STUCK] sensor recovered");
      }
      else
      {
        stuckCounter = 0;
      }
    }

    prevRawForStuck = rawPPM;
  }
  else
  {
    // Missing pulses are not evidence of an uninterrupted flatline.
    stuckCounter = 0;
    prevRawForStuck = -1;
    sensorStuck = false;
  }

}

static void updateFaultLatch(bool validMeasurement)
{
  // Fault latching applies to invalid measurements, not a flatline suspicion.
  if (validMeasurement)
  {
    consecutiveGood++;
    consecutiveFaults = 0;

    if (faultLatched && consecutiveGood >= FAULT_CLEAR_COUNT)
    {
      faultLatched       = false;
      consecutiveGood    = 0;

      Serial.println("[FAULT] latch cleared");
    }
  }
  else
  {
    consecutiveFaults++;
    consecutiveGood = 0;
    totalFaultCount++;

    if (!faultLatched && consecutiveFaults >= FAULT_LATCH_COUNT)
    {
      faultLatched = true;

      /* [v6.9 FIX 6] Reset median consensus count on fault latch entry.
       * A partially accumulated consensus count at the moment the latch
       * fires would cause a spurious consensus override immediately after
       * latch clearance. Resetting here ensures the override can only
       * trigger after a full MEDIAN_CONSENSUS_COUNT fresh agreements. */
      medianConsensusCount = 0;

      diagState = "FAULT_LATCHED";

      Serial.print("[FAULT] latched after ");
      Serial.print(consecutiveFaults);
      Serial.println(" consecutive faults");
    }
  }
}

static bool acceptAndSmoothPWM(long rawPPM)
{
  // Large valid measurements pass to the existing median/rate consensus.
  // The old >3000 clamp could permanently reject real sustained high CO2.
  bool validMeasurement = (rawPPM >= 0);

  updateFaultLatch(validMeasurement);

  /* --------------------------------------------------------
   * [NEW v6.7] LAYER 10 — Get adaptive rate-of-change limit.
   *
   * Replaces the hardcoded 500 ppm threshold. Stored in
   * adaptiveRateLimit for serial diagnostic output.
   * -------------------------------------------------------- */
  adaptiveRateLimit = getAdaptiveRateLimit();

  if (validMeasurement && firstStepDone)
  {
    float delta = abs(rawPPM - lastValidPPM);

    if (delta > adaptiveRateLimit)
    {
      rateRejectCounter++;

      diagState = "RATE_REJECT";

      Serial.print("[RATE] rejected delta=");
      Serial.print(delta);

      Serial.print(" limit=");
      Serial.println(adaptiveRateLimit);

      Serial.print("[RATE] reject counter=");
      Serial.println(rateRejectCounter);

      /* ------------------------------------------------------
       * [NEW v6.7] MEDIAN CONSENSUS OVERRIDE (part of Layer 7)
       *
       * If the median is ready AND it agrees with the raw
       * reading direction AND MEDIAN_CONSENSUS_COUNT
       * consecutive cycles have shown this, the change is
       * real (not a spike) and we override the rate rejection.
       *
       * The median limit is 1.5× the adaptive limit (but
       * capped at 1200 ppm) because the median has already
       * filtered single-sample noise.
       *
       * Example:
       *   Real CO2 jumps 400 → 950 ppm (many people enter).
       *   delta = 550 > 500 → rate-reject.
       *   But median after 3 cycles also shows ~950 ppm.
       *   medianDelta = 550 < 750 (1.5 × 500).
       *   consensus count reaches 3 → override accepted.
       * ------------------------------------------------------ */
      if (medianReady)
      {
        long  medianVal   = computeMedian();
        float medianDelta = abs((float)medianVal - lastValidPPM);
        float medianLimit = min(adaptiveRateLimit * 1.5f, 1200.0f);

        /* Check that raw and median agree on direction */
        bool rawAbove    = (rawPPM    > lastValidPPM);
        bool medianAbove = (medianVal > lastValidPPM);
        bool directionMatch = (rawAbove == medianAbove);

        if (directionMatch && medianDelta <= medianLimit)
        {
          medianConsensusCount++;

          Serial.print("[MEDIAN] consensus count=");
          Serial.println(medianConsensusCount);

          if (medianConsensusCount >= MEDIAN_CONSENSUS_COUNT)
          {
            /* Override: use median value instead of raw */
            rawPPM        = medianVal;
            validMeasurement = true;
            rateRejectCounter = 0;

            diagState = "OK";

            Serial.print("[MEDIAN] consensus override accepted val=");
            Serial.println(medianVal);
          }
          else
          {
            /* Not enough consensus yet: still reject this cycle */
            totalMedianRejectCount++;
            validMeasurement = false;
          }
        }
        else
        {
          /* Direction mismatch: reset consensus, reject */
          medianConsensusCount = 0;
          totalMedianRejectCount++;
          validMeasurement = false;
        }
      }
      else
      {
        /* Median not ready yet: apply existing logic below */
        validMeasurement = false;
      }

      /*
      * CONTROLLED RECOVERY (original logic, unchanged)
      *
      * If many consecutive measurements disagree with
      * the stored baseline, the baseline itself is
      * probably corrupted.
      *
      * Slowly move toward new measurements instead
      * of instantly trusting them.
      */

      if (!validMeasurement && rateRejectCounter >= 6)
      {
        Serial.println("[RATE] controlled recovery");

        diagState = "RATE_RECOVERY";

        /*
        * Move baseline slowly toward reality
        */

        lastValidPPM =
            lastValidPPM * 0.85f +
            rawPPM       * 0.15f;

        ppm5 = lastValidPPM;

        controlledRecoveryActive = true;

        validMeasurement = true;
      }
      /* [v6.9 FIX 3] The original code had a no-op else-if here:
       *   else if (!validMeasurement) { validMeasurement = false; }
       * validMeasurement is already false at this point on all paths
       * that reach here (median not ready, direction mismatch, or
       * consensus count not yet reached). The branch was removed. */
    }
    else
    {
      /*
      * Measurement looks physically plausible again.
      */

      rateRejectCounter    = 0;
      medianConsensusCount = 0;  // [NEW v6.7] reset consensus on plausible reading
      controlledRecoveryActive = false;
    }
  }

  if (validMeasurement)
  {
    /*
    * During controlled recovery we already updated
    * lastValidPPM gradually.
    *
    * Avoid instantly overwriting it with rawPPM.
    */

    if (!controlledRecoveryActive)
    {
      ppm5 = rawPPM;

      lastValidPPM = ppm5;
    }

    /* [NEW v6.7] Watchdog: record time of last accepted reading.
     *
     * [v6.9 FIX 2] Moved outside the !controlledRecoveryActive guard.
     * Previously, a controlled recovery that lasted longer than
     * WATCHDOG_TIMEOUT_MS (5 min) would trigger a watchdog restart
     * even though the system was actively processing measurements.
     * The watchdog must be fed on every accepted path, including
     * controlled recovery, to reflect that the measurement pipeline
     * is alive and functioning. */
    lastValidReadingTime = millis();

    updateDailyMinimum(ppm5);

    if (hadRecentInvalidMeasurement)
    {
      diagState = "OK_RECOVERED";

      hadRecentInvalidMeasurement = false;
    }
    else
    {
      if (!controlledRecoveryActive && !faultLatched)
      {
        /* --------------------------------------------------------
         * [v6.11] TREND-AWARE OK STATE
         *
         * Replace the static "OK" tag with a context-aware variant
         * that reflects the current CO2 trend from linear regression.
         *
         * This gives the dashboard message a live indication of
         * whether the air quality is stable, improving, or worsening
         * even during fully normal operation.
         *
         * Thresholds (slope in ppm/ms x 5000 ms interval):
         *
         *   |lrCoef[0]| < 0.000005  -> flat / stable  -> OK
         *   lrCoef[0]  >  0.000005  -> rising CO2     -> OK_RISING
         *   lrCoef[0]  < -0.000005  -> falling CO2    -> OK_FALLING
         *
         * The same 0.000005 threshold is already used in the
         * userMsg selection block below, keeping both consistent.
         * -------------------------------------------------------- */
        if (abs(lrCoef[0]) < 0.000005)
        {
          diagState = "OK";
        }
        else if (lrCoef[0] > 0)
        {
          diagState = "OK_RISING";
        }
        else
        {
          diagState = "OK_FALLING";
        }
      }
    }

    if (firstStepDone)
    {
      /* --------------------------------------------------------
       * [NEW v6.7] ADAPTIVE ALPHA — replaces fixed 0.7/0.3 split.
       *
       * Priority order (highest wins):
       *   1. faultLatched            → 0.05 (conservative)
       *   2. controlledRecoveryActive → 0.10 (conservative, unchanged from v6)
       *   3. Normal: getAdaptiveAlpha(delta) based on |ppm5 - smoothPPM|
       *
       * The median (Layer 7) ensures large deltas are only seen
       * when the change is real and sustained. Without the median,
       * a spike would give a large delta and a high alpha, which
       * would corrupt smoothPPM. With the median acting as a
       * pre-filter, high alpha is safe.
       * -------------------------------------------------------- */

      float delta = abs(ppm5 - smoothPPM);

      if (faultLatched)
      {
        /* Fault latched: extremely conservative, almost hold */
        adaptiveAlpha = 0.05f;
      }
      else if (controlledRecoveryActive)
      {
        /* Conservative smoothing during controlled recovery (v6 unchanged) */
        adaptiveAlpha = 0.10f;
      }
      else
      {
        /* Normal operation: adaptive alpha based on change magnitude */
        adaptiveAlpha = getAdaptiveAlpha(delta);
      }

      smoothPPM =
          (1.0f - adaptiveAlpha) * smoothPPM +
          adaptiveAlpha          * ppm5;
    }
    else
    {
      /* First reading: initialize smoother directly */
      smoothPPM = ppm5;

      firstStepDone = true;

      /* [NEW v6.7] Initialize watchdog on first valid reading */
      lastValidReadingTime = millis();
    }
  }
  else
  {
    hadRecentInvalidMeasurement = true;

    if (
        diagState != "RATE_REJECT"   &&
        diagState != "FAULT_LATCHED" &&  // [NEW v6.7] preserve latched state
        diagState != "SENSOR_STUCK"    // [NEW v6.7] preserve stuck state
       )
    {
      diagState = "SENSOR_RECOVERY";
    }

    ppm5 = lastValidPPM;

    /* [v6.9 FIX 4] Both branches of the original if (faultLatched) / else
     * assigned the same value (0.05f), making the conditional dead code.
     * Replaced with a single assignment. 0.05f is the correct conservative
     * alpha for all invalid-measurement fallback paths: it almost holds the
     * smoother still while still allowing negligible drift toward lastValidPPM.
     * This covers faultLatched, sensorStuck, PWM timeout, and range errors. */
    adaptiveAlpha = 0.05f;

    smoothPPM =
        (1.0f - adaptiveAlpha) * smoothPPM +
        adaptiveAlpha           * ppm5;
  }

  return validMeasurement;
}

static void readAndPublishUart()
{
  /* --------------------------------------------------------
   * [NEW v6.8] UART CO2 READ — cross-check against PWM value.
   *
   * Called here, after the full PWM acquisition pipeline,
   * so the two reads cannot interfere with each other.
   *
   * V13 contains a numeric value after a valid UART read. On a read
   * failure, publish N/A so the server does not retain a stale number.
   *
   * lastUartPPM is stored globally for the serial diagnostic
   * block below.
   *
   * V21 is written every cycle with the current abcEnabled
   * state so the dashboard ABC button stays in sync after
   * any restart or Blynk reconnect.
   * -------------------------------------------------------- */

  watchdogTrace(WB_UART);
  lastUartPPM = readCO2UART();

  if (lastUartPPM >= 0 && firstStepDone)
  {
    Blynk.virtualWrite(13, lastUartPPM);

    Serial.print("[UART vs PWM] UART=");
    Serial.print(lastUartPPM);
    Serial.print("  PWM=");
    Serial.print((long)smoothPPM);
    Serial.print("  DELTA=");
    Serial.println(lastUartPPM - (long)smoothPPM);
  }
  else if(lastUartPPM < 0) {
    // Replace the retained V13 value so consumers do not mistake it for live UART.
    Blynk.virtualWrite(13, "N/A");
  }

}

static void evaluateHealthAndPublishMessage(long pwmRawForHealth, String &finalMsg)
{
  /* --------------------------------------------------------
   * LAYER 12 — Adaptive offset fault detection.
   *
   * Evaluated once per minute on the raw PWM and UART paths.
   * Invalid, missing or strongly disagreeing channels inhibit recovery.
   * -------------------------------------------------------- */
  watchdogTrace(WB_HEALTH);
  checkOffsetFault(pwmRawForHealth, lastUartPPM, t, h);
  watchdogTrace(WB_PUBLISH);
  if (offsetRecoveryActive) diagState = "OFFSET_RECOVERY";
  else if (health.state >= CH_SUSPECT && diagState.startsWith("OK")) diagState = "OFFSET_SUSPECT";
  else if (sensorStuck && diagState.startsWith("OK")) diagState = "FLATLINE_SUSPECT";
  const bool envFresh=sensor_fresh(envHasReading,(uint32_t)millis(),envLastValidMs,ENV_FRESHNESS_MS);
  finalMsg = co2Fresh ? userMsg + " [" + diagState + "]" : String("CO2 unavailable [CO2_STALE] [") + diagState + "]";
  if(!envFresh) finalMsg += " [DHT_STALE]";
  if(lastUartPPM < 0) finalMsg += " [UART_STALE]";
  /* V3 is already displayed and logged by the existing dashboards. Keep the
   * bounded summary independent of diagState and never include credentials. */
  char healthBrief[112];
  unsigned long advisoryMinutes=health.advisory_quiet?(unsigned long)(millis()-health.advisory_quiet_ms)/60000UL:0UL;
  unsigned long highQuiet=health.quiet?(unsigned long)(millis()-health.quiet_ms)/60000UL:0UL;
  int briefLen=snprintf(healthBrief,sizeof(healthBrief)," {H:%s A:%s n:%u aq:%lu ar:%u ad:%d ae:%u hs:%u hn:%u hq:%lu hg:%u}",
    healthStateName(health.state), healthAdvisoryName(health), (unsigned)health.count,
    advisoryMinutes, (unsigned)health.advisory_range30, (int)health.advisory_trend30,
    (unsigned)health.advisory_env, health.candidate?(unsigned)health.step_size:0U,
    (unsigned)(health.noise+0.5f), highQuiet,
    (unsigned)healthAutoResetAllowed());
  // Blynk 0.6.1 reserves 6 bytes for "vw", the V3 pin and terminators.
  if(briefLen>0 && (size_t)briefLen<sizeof(healthBrief) && finalMsg.length()+(size_t)briefLen<=BLYNK_MAX_SENDBYTES-6U) {
    finalMsg += healthBrief;
  } else {
    // Preserve the two states if an unusually long operational message leaves
    // insufficient room for the detailed summary. Full details stay on serial.
    snprintf(healthBrief,sizeof(healthBrief)," {H:%s A:%s}",healthStateName(health.state),healthAdvisoryName(health));
    if(finalMsg.length()+strlen(healthBrief)<=BLYNK_MAX_SENDBYTES-6U) finalMsg += healthBrief;
  }

  Blynk.virtualWrite(21, abcEnabled ? 1 : 0);

  if (counterLoos > 5 || !co2Fresh || !envFresh || lastUartPPM < 0)
  {
    Blynk.virtualWrite(
        VirtualPinMSG,
        finalMsg
    );
  }
  else
  {
    Blynk.virtualWrite(
        VirtualPinMSG,
        "--> Initializacia senzora <--"
    );
  }

}

static void updateTrends()
{
  updateArray();

  simpLinReg(timeArray, ppmArray, lrCoef, arrayLen);

}

void sendUptime()
{
  serviceNetworkAndJournal();

  readEnvironment();
  if (sensorWarmupInProgress()) return;
  if(sensor_cold_warming(coldWarmupRequired,(uint32_t)millis(),coldWarmupStart)) {
    if(envHasReading) { Blynk.virtualWrite(10,smoothTemp); Blynk.virtualWrite(11,smoothHum); }
    Blynk.virtualWrite(13,"N/A");
    Blynk.virtualWrite(21,abcEnabled ? 1 : 0);
    const bool envOk=sensor_fresh(envHasReading,(uint32_t)millis(),envLastValidMs,ENV_FRESHNESS_MS);
    Blynk.virtualWrite(VirtualPinMSG,envOk?"Sensor warming up [COLD_WARMUP]":"Sensor warming up [COLD_WARMUP] [DHT_STALE]");
    watchdogTrace(WB_IDLE);
    return;
  }
  coldWarmupRequired=false;

  watchdogTrace(WB_PWM);
  long rawPPM = readCO2PWM();
  const long pwmRawForHealth = rawPPM;

  trackPWMQuality(rawPPM);

  bool validMeasurement = acceptAndSmoothPWM(rawPPM);
  co2Fresh = validMeasurement;

  serviceReadingWatchdog(validMeasurement);

  updateTrends();

  updateIndicatorsAndAirMessage();

  String finalMsg;

  publishPrimaryMeasurements();

  readAndPublishUart();

  evaluateHealthAndPublishMessage(pwmRawForHealth, finalMsg);

  printCycleDiagnostics();

  watchdogTrace(WB_IDLE);
  // No scheduled reboot: normal uptime does not reset learned history.

}

/* ============================================================
 * SETUP
 * ============================================================ */

void setup()
{
  Serial.begin(115200);

  delay(1000);

  Serial.println();
  Serial.println("===== BOOT START =====");
  Serial.print("Firmware version: ");
  Serial.println(FIRMWARE_VERSION);
  const struct rst_info *resetInfo=ESP.getResetInfoPtr();
  bootResetReason=resetInfo && resetInfo->reason<=6?(uint8_t)resetInfo->reason:255;
  coldWarmupRequired=sensor_cold_boot(bootResetReason);
  coldWarmupStart=(uint32_t)millis();
  Serial.print("[BOOT] ESP reset reason: ");Serial.println(ESP.getResetReason());
  watchdogTraceBoot();
  ch_init(&health);
  healthLoadRtc();
  restartJournalBegin();
  healthCheckpointBegin();

  /* [NEW v6.8] Initialise SoftwareSerial for MH-Z19 UART.
   * Must be called before the first sendUptime() runs.
   * 9600 baud is the fixed MH-Z19 UART baud rate.
   * If the UART wires are not yet connected this call is
   * harmless — readCO2UART() will simply time out every
   * cycle until the wires are added. */
  uartSerial.begin(9600);

  Serial.print("[UART] SoftSerial started — RX=GPIO");
  Serial.print(SW_UART_RX);
  Serial.print("  TX=GPIO");
  Serial.println(SW_UART_TX);

  // Bias the input high when the sensor is disconnected to avoid a floating interrupt source.
  pinMode(pwmPin, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(pwmPin), onCO2PWMEdge, CHANGE);

  pinMode(ledPinG, OUTPUT);
  pinMode(ledPinO, OUTPUT);
  pinMode(ledPinR, OUTPUT);

  WiFi.persistent(false);

  WiFi.disconnect(true);

  delay(200);

  WiFi.mode(WIFI_STA);

  WiFi.setSleepMode(WIFI_NONE_SLEEP);

  dht.begin();

  Blynk.config(auth, server, MY_BLYNK_PORT);
  connectToWiFi();
  timeClient.begin();

  lastDailyReset = millis();

  /* Start the five-minute accepted-reading grace period at boot. */
  lastValidReadingTime = millis();

  /* [NEW v6.7] Initialize median buffer to a safe
   * baseline value so that if computeMedian() is
   * called before the buffer is fully warmed up,
   * it returns a plausible starting point rather
   * than 0 ppm. */
  for (int i = 0; i < MEDIAN_WINDOW; i++)
    medianBuffer[i] = 400;

  timer.setInterval(1000L, sendTelemetryHeartbeat);
  timer.setInterval(5000L, sendUptime);

  Serial.println("System ready");
}

/* ============================================================
 * LOOP
 * ============================================================ */

void loop()
{
  if (Blynk.connected()) Blynk.run();

  timer.run();
}
