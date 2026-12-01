// ============================================================================
// PENS - Sistem Pengaturan Komputer (SPK)
// Firmware Kontrol Kecepatan (RPM) Motor DC 24V Berbasis 2-DOF PID Diskrit
// Target Utama: Arduino DUE (SAM3X8E 32-bit ARM Cortex-M3 — Modul Praktikum 4)
// Kompatibel juga: Arduino Uno (ATmega328P) / Arduino Mega 2560 (ATmega2560)
//
// Keunggulan Teknis:
//   - Hard Real-Time Sampling 20 Hz via Hardware Timer TC1 Ch0 (TC3_IRQn) di DUE
//   - Full 4x Quadrature Gray-Code Decoding (CW +RPM / CCW -RPM) di Pin 50 & 52
//   - Arsitektur 2-DOF PID: Feedforward + Deadzone + Voltage Comp (A10) + Anti-Windup
//   - Bidirectional Dual-PWM Driver IBT-2 BTN7960B (RPWM Pin 2 / LPWM Pin 3)
//   - Trapezoidal Ramp Slew-Rate Limiter untuk pembalikan arah mulus
//   - Proteksi Aktif ACS712 (A11): Soft Current Limiter + Stall Fault Guard
//   - Protokol Serial R/W 115200 baud zero-heap + sinkron LCD 16x2 & Rotary Encoder
// ============================================================================

#include <LiquidCrystal.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#if defined(ARDUINO_ARCH_SAM)
#include <avr/dtostrf.h>
#endif
#include "config.h"
#include "pid_controller.h"

// --- Objek Hardware ---
LiquidCrystal lcd(PIN_LCD_RS, PIN_LCD_EN, PIN_LCD_D4, PIN_LCD_D5, PIN_LCD_D6, PIN_LCD_D7);
DiscretePID pid(DEFAULT_KP, DEFAULT_KI, DEFAULT_KD, PWM_MIN, PWM_MAX, PID_DERIV_FILTER_ALPHA);

// --- Enum & State Sistem ---
enum ControlMode : uint8_t {
  MODE_OPEN_LOOP = 0,
  MODE_CLOSED_PID = 1
};

enum LcdPage : uint8_t {
  PAGE_MONITOR = 0,   // PWM, V, RPM, SP
  PAGE_PID_TUNE = 1,  // Edit Kp, Ki, Kd lokal
  PAGE_MODE = 2       // Pilih PID/OPEN & START/STOP
};

enum KeypadButton : uint8_t {
  KEY_NONE = 0,
  KEY_RIGHT,
  KEY_UP,
  KEY_DOWN,
  KEY_LEFT,
  KEY_SELECT
};

// Bitmask flag telemetri (kolom ke-15 pada frame T,...)
static const uint8_t FLAG_FF_ENABLED     = (1 << 0);
static const uint8_t FLAG_VCOMP_ENABLED  = (1 << 1);
static const uint8_t FLAG_CURR_LIMITED   = (1 << 2);
static const uint8_t FLAG_RAMP_ENABLED   = (1 << 3);
static const uint8_t FLAG_HW_TIMER_ON    = (1 << 4);
static const uint8_t FLAG_LINK_LOST      = (1 << 5);

// Jumlah tepi encoder per satu siklus periode (1 siklus quadrature = 4 tepi di mode 4x)
#if MOTOR_ENC_QUADRATURE && (MOTOR_ENC_DECODE_MODE == 4)
static const uint8_t EDGES_PER_CYCLE = 4;
#else
static const uint8_t EDGES_PER_CYCLE = 1;
#endif

// --- Gray-Code Quadrature LUT 4x (index = (prevAB << 2) | currAB) ---
static const int8_t QDEC_TABLE[16] = {
   0, -1,  1,  0,
   1,  0,  0, -1,
  -1,  0,  0,  1,
   0,  1, -1,  0
};

// --- Variabel Volatile Interrupt ---
volatile long g_motorPulses = 0;
volatile uint8_t g_prevEncAB = 0;
volatile uint32_t g_lastEdgeUs = 0;      // waktu tepi encoder terakhir (metode M/T)
volatile uint32_t g_cycleStartUs = 0;    // awal siklus encoder berjalan (metode periode)
volatile uint32_t g_cyclePeriodUs = 0;   // lama siklus encoder terakhir yang selesai
volatile uint8_t g_edgeInCycle = 0;
volatile int8_t g_cycleDir = 0;
volatile bool g_encInvertDir = (MOTOR_ENC_INVERT_DIR != 0);
volatile int16_t g_rotaryDelta = 0;
volatile uint32_t g_lastRotaryUs = 0;

#if USE_DUE_HW_TIMER
volatile bool g_hwTickReady = false;
volatile long g_hwLatchedPulses = 0;
volatile uint32_t g_hwLatchedEdgeUs = 0;
volatile uint32_t g_hwTickUs = 0;
uint32_t g_hwConsumedTickUs = 0;
#endif

// --- State Kontrol & Telemetri ---
ControlMode g_mode = MODE_CLOSED_PID;
bool g_running = false;
bool g_estopLatched = false;
bool g_stallFault = false;

float g_targetSetpointRpm = 350.0f;
float g_rampedSetpointRpm = 350.0f;
float g_rampRateRpmPerSec = DEFAULT_RAMP_RATE; // 0 = Step instan

float g_actualRpm = 0.0f;
float g_filteredRpm = 0.0f;
// Tiga estimator RPM dari pulsa yang sama (semua belum difilter)
float g_rpmFreq = 0.0f;    // frekuensi: pulsa per jendela Ts
float g_rpmPeriod = 0.0f;  // periode: waktu satu siklus encoder
float g_rpmMt = 0.0f;      // M/T: pulsa dibagi waktu antar tepi sebenarnya
uint8_t g_estimatorSel = 0; // 0 = frekuensi, 1 = periode, 2 = M/T (dipakai sebagai umpan balik)
uint32_t g_prevWindowEdgeUs = 0;
bool g_haveWindowEdge = false;

// Integritas link serial & watchdog
uint8_t g_txSeq = 0;
uint16_t g_rxCrcErrors = 0;
bool g_wdEnabled = true;
bool g_wdArmed = false;     // aktif setelah heartbeat pertama dari PC
bool g_linkLost = false;
uint32_t g_lastHostMs = 0;

float g_supplyVoltage = VOLTAGE_NOMINAL_24V;
float g_motorCurrentAmp = 0.0f;
float g_acsOffsetMv = ACS712_OFFSET_MV;
float g_motorPpr = DEFAULT_MOTOR_PPR;
int16_t g_manualPwm = 120;
int16_t g_currentPwm = 0;

// --- State 2-DOF Feedforward, Voltage Comp & Current Safety ---
bool g_ffEnabled = (DEFAULT_FF_ENABLED != 0);
float g_kff = DEFAULT_KFF;
float g_deadzonePwm = DEFAULT_DEADZONE_PWM;
float g_lastFfPwm = 0.0f;
bool g_vcompEnabled = (DEFAULT_VCOMP_ENABLED != 0);

float g_currentLimitAmp = DEFAULT_CURRENT_LIMIT_A;
float g_pwmCurrentCap = 255.0f;
bool g_currentLimited = false;
uint32_t g_stallTimerMs = 0;

// --- State UI LCD & Input Lokal ---
LcdPage g_lcdPage = PAGE_MONITOR;
uint8_t g_pidEditIndex = 0;  // 0=Kp, 1=Ki, 2=Kd
uint32_t g_lastKeyMs = 0;
bool g_rotBtnPressed = false;
bool g_rotBtnLongHandled = false;
uint32_t g_rotBtnPressStartMs = 0;

// --- Penjadwalan Non-Blocking ---
uint32_t g_lastPidMs = 0;
uint32_t g_lastLcdMs = 0;
uint32_t g_sessionStartMs = 0;

// --- Buffer Serial Non-Blocking (Tanpa Heap String) ---
static const uint8_t RX_BUF_SIZE = 96;
char g_rxBuf[RX_BUF_SIZE];
uint8_t g_rxIdx = 0;

// ============================================================================
// INTERRUPT SERVICE ROUTINES (ISR)
// ============================================================================

void isrMotorEncoder() {
#if MOTOR_ENC_QUADRATURE && (MOTOR_ENC_DECODE_MODE == 4)
  const uint8_t currAB =
      ((digitalRead(PIN_MOTOR_ENC_A) ? 1 : 0) << 1) |
      (digitalRead(PIN_MOTOR_ENC_B) ? 1 : 0);
  const int8_t delta = QDEC_TABLE[(g_prevEncAB << 2) | currAB];
  g_prevEncAB = currAB;
  const int8_t step = g_encInvertDir ? -delta : delta;
#elif MOTOR_ENC_QUADRATURE
  const bool bState = digitalRead(PIN_MOTOR_ENC_B);
  const int8_t step = g_encInvertDir ? (bState ? 1 : -1) : (bState ? -1 : 1);
#else
  const int8_t step = 1;
#endif
  if (step == 0) return;
  g_motorPulses += step;

  // Cap waktu tepi untuk estimator periode dan M/T
  const uint32_t nowUs = micros();
  const bool wasStopped = (nowUs - g_lastEdgeUs) > 250000UL;
  g_lastEdgeUs = nowUs;
  if (step != g_cycleDir || wasStopped) {
    // arah berbalik atau baru bergerak lagi setelah diam: siklus berjalan tidak sah
    g_cycleDir = step;
    g_edgeInCycle = 0;
    g_cycleStartUs = nowUs;
    g_cyclePeriodUs = 0;
  } else if (++g_edgeInCycle >= EDGES_PER_CYCLE) {
    g_edgeInCycle = 0;
    g_cyclePeriodUs = nowUs - g_cycleStartUs;
    g_cycleStartUs = nowUs;
  }
}

void isrRotaryEncoder() {
  const uint32_t nowUs = micros();
  if ((nowUs - g_lastRotaryUs) < ROT_ENC_DEBOUNCE_US) {
    return;
  }
  g_lastRotaryUs = nowUs;

  // Pada FALLING edge CLK: jika DT HIGH -> CW (+1), jika DT LOW -> CCW (-1)
  if (digitalRead(PIN_ROT_ENC_DT) == HIGH) {
    g_rotaryDelta++;
  } else {
    g_rotaryDelta--;
  }
}

#if USE_DUE_HW_TIMER
// Hardware Timer Interrupt 20 Hz (TC1 Channel 0 / TC3_IRQn) di Arduino DUE.
// Mengunci pulsa encoder tepat pada jendela 50.000 ms (jitter < 2 us)
// terlepas dari durasi lcd.print() atau Serial.print() di main loop.
void setupDueHardwareTimer20Hz() {
  pmc_set_writeprotect(false);
  pmc_enable_periph_clk(ID_TC3);

  // Waveform mode, trigger on RC compare, clock = MCK / 128 = 656,250 Hz
  TC_Configure(TC1, 0,
               TC_CMR_WAVE |
               TC_CMR_WAVSEL_UP_RC |
               TC_CMR_TCCLKS_TIMER_CLOCK4);

  const uint32_t rcTicks =
      (uint32_t)(((uint64_t)(VARIANT_MCK / 128UL) * PID_SAMPLE_TIME_MS) / 1000UL);
  TC_SetRC(TC1, 0, rcTicks);
  TC_Start(TC1, 0);

  TC1->TC_CHANNEL[0].TC_IER = TC_IER_CPCS;
  TC1->TC_CHANNEL[0].TC_IDR = ~TC_IER_CPCS;
  NVIC_ClearPendingIRQ(TC3_IRQn);
  NVIC_SetPriority(TC3_IRQn, 2);
  NVIC_EnableIRQ(TC3_IRQn);
}

void TC3_Handler() {
  TC_GetStatus(TC1, 0);
  // Interrupt encoder berprioritas lebih tinggi dari TC3, jadi pengambilan
  // hitungan harus atomik agar tidak ada pulsa yang hilang di antara baca dan nol.
  // Hitungan dijumlahkan supaya tick yang terlewat oleh loop() tidak membuang pulsa.
  noInterrupts();
  g_hwLatchedPulses += g_motorPulses;
  g_motorPulses = 0;
  g_hwLatchedEdgeUs = g_lastEdgeUs;
  g_hwTickUs = micros();
  g_hwTickReady = true;
  interrupts();
}
#endif

// ============================================================================
// FUNGSI AKTUATOR MOTOR BIDIRECTIONAL & SENSOR TEGANGAN / ARUS
// ============================================================================

void applyMotorPwmFloat(float pwmFloat) {
  const float clampedF = constrain(pwmFloat, (float)PWM_MIN, (float)PWM_MAX);
  g_currentPwm = (int16_t)lroundf(clampedF);
  const float absF = fabsf(clampedF);
  // Peta langsung skala -255..+255 ke resolusi PWM hardware (12-bit 0..4095 di DUE = 16x lebih halus)
  const int16_t hwMag = (int16_t)constrain(
      (long)lroundf(absF * ((float)PWM_HW_MAX / 255.0f)), 0L, (long)PWM_HW_MAX);

#if MOTOR_DRIVER_MODE == 0
  // H-Bridge 3-pin (L298N / L293D / TB6612)
  if (hwMag == 0) {
    digitalWrite(PIN_MOTOR_IN1, LOW);
    digitalWrite(PIN_MOTOR_IN2, LOW);
    analogWrite(PIN_MOTOR_PWM, 0);
  } else if (clampedF > 0.0f) {
    digitalWrite(PIN_MOTOR_IN1, HIGH);
    digitalWrite(PIN_MOTOR_IN2, LOW);
    analogWrite(PIN_MOTOR_PWM, hwMag);
  } else {
    digitalWrite(PIN_MOTOR_IN1, LOW);
    digitalWrite(PIN_MOTOR_IN2, HIGH);
    analogWrite(PIN_MOTOR_PWM, hwMag);
  }
#elif MOTOR_DRIVER_MODE == 1
  // Single DIR + PWM (Cytron MD10C)
  digitalWrite(PIN_MOTOR_IN1, (clampedF >= 0.0f) ? HIGH : LOW);
  analogWrite(PIN_MOTOR_PWM, hwMag);
#elif MOTOR_DRIVER_MODE == 2
  // Dual PWM (BTS7960 / IBT-2): RPWM = PIN_MOTOR_PWM (Pin 2), LPWM = PIN_MOTOR_IN1 (Pin 3)
  if (clampedF > 0.0f && hwMag > 0) {
    analogWrite(PIN_MOTOR_IN1, 0);
    analogWrite(PIN_MOTOR_PWM, hwMag);
  } else if (clampedF < 0.0f && hwMag > 0) {
    analogWrite(PIN_MOTOR_PWM, 0);
    analogWrite(PIN_MOTOR_IN1, hwMag);
  } else {
    // Active Stop Brake (RPWM=0, LPWM=0)
    analogWrite(PIN_MOTOR_PWM, 0);
    analogWrite(PIN_MOTOR_IN1, 0);
  }
#endif
}

void applyMotorPwm(int16_t pwmValue) {
  applyMotorPwmFloat((float)pwmValue);
}

float computeFeedforwardPwm(float spRpm) {
  if (!g_ffEnabled || fabsf(spRpm) < 1.0f) {
    return 0.0f;
  }
  const float dir = (spRpm >= 0.0f) ? 1.0f : -1.0f;
  return (g_kff * spRpm) + (dir * g_deadzonePwm);
}

float computeVoltageScale() {
  if (!g_vcompEnabled || g_supplyVoltage < VCOMP_MIN_VOLTAGE) {
    return 1.0f;
  }
  return constrain(VOLTAGE_NOMINAL_24V / g_supplyVoltage, VCOMP_MIN_SCALE, VCOMP_MAX_SCALE);
}

void stopMotorImmediate(bool isEstop) {
  g_running = false;
  if (isEstop) {
    g_estopLatched = true;
  }
  g_stallTimerMs = 0;
  g_pwmCurrentCap = 255.0f;
  g_currentLimited = false;
  g_lastFfPwm = 0.0f;
  applyMotorPwm(0);
  pid.reset(g_filteredRpm);
}

void startMotor() {
  g_linkLost = false;
  g_estopLatched = false;
  g_stallFault = false;
  g_stallTimerMs = 0;
  g_pwmCurrentCap = 255.0f;
  g_currentLimited = false;
  g_running = true;
  if (g_rampRateRpmPerSec > 0.0f) {
    g_rampedSetpointRpm = g_filteredRpm;
  } else {
    g_rampedSetpointRpm = g_targetSetpointRpm;
  }
  if (g_mode == MODE_CLOSED_PID) {
    if (g_currentPwm != 0) {
      const float uFf = computeFeedforwardPwm(g_rampedSetpointRpm);
      const float vScale = computeVoltageScale();
      pid.bumplessInit((float)g_currentPwm, g_filteredRpm, uFf, vScale);
    } else {
      // Cold start dari kondisi berhenti: integral mulai dari 0 agar Feedforward 2-DOF langsung bekerja
      pid.reset(g_filteredRpm);
    }
  }
}

void updateSupplyVoltage() {
  long adcSum = 0;
  for (uint8_t i = 0; i < 4; i++) {
    adcSum += analogRead(PIN_VOLTAGE_ADC);
  }
  const float rawAdc = (float)adcSum * 0.25f;
#if VOLTAGE_FALLBACK_DEMO
  if (rawAdc < (ADC_MAX_COUNTS * 0.01f)) {
    g_supplyVoltage = VOLTAGE_NOMINAL_24V;
    return;
  }
#endif
  const float measuredV = (rawAdc * ADC_VREF / ADC_MAX_COUNTS) * VOLTAGE_DIVIDER_RATIO;
  g_supplyVoltage = (VOLTAGE_EMA_ALPHA * measuredV) + ((1.0f - VOLTAGE_EMA_ALPHA) * g_supplyVoltage);
}

void updateMotorCurrent() {
#if defined(PIN_CURRENT_ADC)
  long adcSum = 0;
  for (uint8_t i = 0; i < 4; i++) {
    adcSum += analogRead(PIN_CURRENT_ADC);
  }
  const float rawAdc = (float)adcSum * 0.25f;
  const float iReadMv = (rawAdc * (ADC_VREF * 1000.0f)) / ADC_MAX_COUNTS;
  float measuredAmp = (iReadMv - g_acsOffsetMv) / ACS712_MV_PER_AMP;
  if (measuredAmp < 0.0f) measuredAmp = -measuredAmp;
  if (g_currentPwm == 0 && measuredAmp < 0.04f) {
    measuredAmp = 0.0f;
  }
  g_motorCurrentAmp =
      (CURRENT_EMA_ALPHA * measuredAmp) + ((1.0f - CURRENT_EMA_ALPHA) * g_motorCurrentAmp);
#else
  g_motorCurrentAmp = 0.0f;
#endif
}

// ============================================================================
// KOMUNIKASI SERIAL R/W (Protokol CSV Terstruktur Backward-Compatible)
// ============================================================================

uint8_t getTelemetryFlags() {
  uint8_t flags = 0;
  if (g_ffEnabled) flags |= FLAG_FF_ENABLED;
  if (g_vcompEnabled) flags |= FLAG_VCOMP_ENABLED;
  if (g_currentLimited) flags |= FLAG_CURR_LIMITED;
  if (g_rampRateRpmPerSec > 0.0f) flags |= FLAG_RAMP_ENABLED;
  if (g_linkLost) flags |= FLAG_LINK_LOST;
#if USE_DUE_HW_TIMER
  flags |= FLAG_HW_TIMER_ON;
#endif
  return flags;
}

uint8_t getRunStateCode() {
  if (g_estopLatched) return 2;
  if (g_stallFault) return 3;
  return g_running ? 1 : 0;
}

// CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF). Uji: "123456789" -> 0x29B1
uint16_t crc16Ccitt(const char* data, size_t len) {
  uint16_t crc = 0xFFFF;
  for (size_t i = 0; i < len; i++) {
    crc ^= (uint16_t)((uint8_t)data[i]) << 8;
    for (uint8_t b = 0; b < 8; b++) {
      crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
    }
  }
  return crc;
}

// Setiap baris keluar diberi akhiran *XXXX (CRC-16 heksadesimal dari isi baris)
void sendFramed(const char* body) {
  char tail[8];
  snprintf(tail, sizeof(tail), "*%04X", (unsigned int)crc16Ccitt(body, strlen(body)));
  Serial.print(body);
  Serial.println(tail);
}

void sendTelemetryFrame(uint32_t nowMs) {
  // Format 19 kolom + CRC (parser lama 12-15 kolom tetap bisa membaca kolom awal):
  // T,<ms>,<sp>,<rpm>,<error>,<pwm>,<volt>,<kp>,<ki>,<kd>,<mode>,<run>,<cur>,<u_ff>,<flags>,
  //   <rpm_frekuensi>,<rpm_periode>,<rpm_mt>,<seq>*<CRC16>
  char spS[10], rpmS[10], errS[10], voltS[8], kpS[10], kiS[10], kdS[10], curS[8], ffS[8];
  char rfS[10], rpS[10], rmS[10];
  char buf[176];

  const float activeSp = (g_rampRateRpmPerSec > 0.0f) ? g_rampedSetpointRpm : g_targetSetpointRpm;
  const float errorVal = (g_mode == MODE_CLOSED_PID) ? (activeSp - g_filteredRpm) : 0.0f;

  dtostrf(activeSp, 1, 2, spS);
  dtostrf(g_filteredRpm, 1, 2, rpmS);
  dtostrf(errorVal, 1, 2, errS);
  dtostrf(g_supplyVoltage, 1, 2, voltS);
  dtostrf(pid.getKp(), 1, 3, kpS);
  dtostrf(pid.getKi(), 1, 3, kiS);
  dtostrf(pid.getKd(), 1, 3, kdS);
  dtostrf(g_motorCurrentAmp, 1, 2, curS);
  dtostrf(g_lastFfPwm, 1, 1, ffS);
  dtostrf(g_rpmFreq, 1, 2, rfS);
  dtostrf(g_rpmPeriod, 1, 2, rpS);
  dtostrf(g_rpmMt, 1, 2, rmS);

  snprintf(buf, sizeof(buf), "T,%lu,%s,%s,%s,%d,%s,%s,%s,%s,%u,%u,%s,%s,%u,%s,%s,%s,%u",
           (unsigned long)(nowMs - g_sessionStartMs), spS, rpmS, errS, (int)g_currentPwm, voltS,
           kpS, kiS, kdS, (unsigned int)g_mode, (unsigned int)getRunStateCode(), curS, ffS,
           (unsigned int)getTelemetryFlags(), rfS, rpS, rmS, (unsigned int)g_txSeq);
  g_txSeq++;
  sendFramed(buf);
}

void sendAck(const char* key, const char* val) {
  char buf[64];
  snprintf(buf, sizeof(buf), "ACK,%s,%s", key, val);
  sendFramed(buf);
}

// ACK berisi nilai yang benar-benar diterapkan (setelah dibatasi), bukan teks kiriman
void sendAckValue(const char* key, float value, uint8_t decimals) {
  char num[14];
  dtostrf(value, 1, decimals, num);
  sendAck(key, num);
}

void sendInfoBanner() {
  char pprS[10];
  char buf[96];
  dtostrf(g_motorPpr, 1, 1, pprS);
#if USE_DUE_HW_TIMER
  const char* timerName = "TC3";
#else
  const char* timerName = "MILLIS";
#endif
  snprintf(buf, sizeof(buf), "INFO,PENS-SPK-PID,v2.1,PPR=%s,ENC=%dX,TIMER=%s,CRC=1,EST=%u,WD=%u",
           pprS, (int)MOTOR_ENC_DECODE_MODE, timerName, (unsigned int)g_estimatorSel,
           (unsigned int)(g_wdEnabled ? 1 : 0));
  sendFramed(buf);
}

void processSerialCommand(char* line) {
  size_t len = strlen(line);
  while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == '\n' || line[len - 1] == ' ')) {
    line[--len] = '\0';
  }
  if (len == 0) return;

  // Baris berakhiran *XXXX diverifikasi CRC-nya; baris tanpa akhiran tetap diterima
  // supaya perintah manual dari Serial Monitor masih bisa dipakai.
  char* star = strrchr(line, '*');
  if (star != nullptr) {
    *star = '\0';
    const uint16_t expected = (uint16_t)strtoul(star + 1, nullptr, 16);
    if (strlen(star + 1) != 4 || crc16Ccitt(line, strlen(line)) != expected) {
      g_rxCrcErrors++;
      sendAckValue("NAK", (float)g_rxCrcErrors, 0);
      return;
    }
  }
  g_lastHostMs = millis();

  char* colon = strchr(line, ':');
  if (colon == nullptr) {
    if (strcmp(line, "HB") == 0) {
      g_wdArmed = true;  // watchdog mulai mengawasi setelah PC terbukti ada
    } else if (strcmp(line, "PING") == 0) {
      sendInfoBanner();
    }
    return;
  }

  *colon = '\0';
  char* key = line;
  char* val = colon + 1;

  if (strcmp(key, "SP") == 0) {
    g_targetSetpointRpm = constrain((float)atof(val), SP_MIN_RPM, SP_MAX_RPM);
    if (g_rampRateRpmPerSec <= 0.0f) {
      g_rampedSetpointRpm = g_targetSetpointRpm;
    }
    sendAckValue("SP", g_targetSetpointRpm, 1);
  } else if (strcmp(key, "KP") == 0) {
    pid.setKp((float)atof(val));
    sendAckValue("KP", pid.getKp(), 3);
  } else if (strcmp(key, "KI") == 0) {
    pid.setKi((float)atof(val));
    sendAckValue("KI", pid.getKi(), 3);
  } else if (strcmp(key, "KD") == 0) {
    pid.setKd((float)atof(val));
    sendAckValue("KD", pid.getKd(), 3);
  } else if (strcmp(key, "PID") == 0) {
    char* c1 = strchr(val, ',');
    if (c1 != nullptr) {
      *c1 = '\0';
      char* c2 = strchr(c1 + 1, ',');
      if (c2 != nullptr) {
        *c2 = '\0';
        const float kp = (float)atof(val);
        const float ki = (float)atof(c1 + 1);
        const float kd = (float)atof(c2 + 1);
        pid.setTunings(kp, ki, kd);
        sendAck("PID", "OK");
      }
    }
  } else if (strcmp(key, "FF") == 0) {
    // Format: FF:<0|1>,<kff>,<deadzone_pwm>
    char* c1 = strchr(val, ',');
    if (c1 != nullptr) {
      *c1 = '\0';
      char* c2 = strchr(c1 + 1, ',');
      g_ffEnabled = (atoi(val) != 0);
      if (c2 != nullptr) {
        *c2 = '\0';
        g_kff = constrain((float)atof(c1 + 1), 0.0f, 5.0f);
        g_deadzonePwm = constrain((float)atof(c2 + 1), 0.0f, 60.0f);
      } else {
        g_kff = constrain((float)atof(c1 + 1), 0.0f, 5.0f);
      }
    } else {
      g_ffEnabled = (atoi(val) != 0);
    }
    sendAck("FF", g_ffEnabled ? "ON" : "OFF");
  } else if (strcmp(key, "VCOMP") == 0) {
    g_vcompEnabled = (atoi(val) != 0);
    sendAck("VCOMP", g_vcompEnabled ? "ON" : "OFF");
  } else if (strcmp(key, "ILIM") == 0) {
    g_currentLimitAmp = constrain((float)atof(val), 0.0f, 5.0f);
    if (g_currentLimitAmp <= 0.05f) {
      g_pwmCurrentCap = 255.0f;
      g_currentLimited = false;
    }
    sendAckValue("ILIM", g_currentLimitAmp, 2);
  } else if (strcmp(key, "RAMP") == 0) {
    g_rampRateRpmPerSec = constrain((float)atof(val), 0.0f, 3000.0f);
    if (g_rampRateRpmPerSec <= 0.0f) {
      g_rampedSetpointRpm = g_targetSetpointRpm;
    }
    sendAckValue("RAMP", g_rampRateRpmPerSec, 0);
  } else if (strcmp(key, "PWM") == 0) {
    g_manualPwm = constrain((int16_t)atoi(val), (int16_t)PWM_MIN, (int16_t)PWM_MAX);
    sendAckValue("PWM", (float)g_manualPwm, 0);
  } else if (strcmp(key, "MODE") == 0) {
    const int modeVal = atoi(val);
    const ControlMode newMode = (modeVal == 0) ? MODE_OPEN_LOOP : MODE_CLOSED_PID;
    if (newMode != g_mode) {
      g_mode = newMode;
      if (g_mode == MODE_CLOSED_PID) {
        if (g_currentPwm != 0) {
          const float uFf = computeFeedforwardPwm(g_rampedSetpointRpm);
          const float vScale = computeVoltageScale();
          pid.bumplessInit((float)g_currentPwm, g_filteredRpm, uFf, vScale);
        } else {
          pid.reset(g_filteredRpm);
        }
      } else {
        g_manualPwm = g_currentPwm;
      }
    }
    sendAck("MODE", (g_mode == MODE_CLOSED_PID) ? "PID" : "OPEN");
  } else if (strcmp(key, "PPR") == 0) {
    const float newPpr = (float)atof(val);
    if (newPpr >= 1.0f && newPpr <= 20000.0f) {
      g_motorPpr = newPpr;
      sendAckValue("PPR", g_motorPpr, 1);
    }
  } else if (strcmp(key, "EST") == 0) {
    // Pilih estimator RPM untuk umpan balik: 0 = frekuensi, 1 = periode, 2 = M/T
    const int sel = atoi(val);
    if (sel >= 0 && sel <= 2) {
      g_estimatorSel = (uint8_t)sel;
    }
    sendAckValue("EST", (float)g_estimatorSel, 0);
  } else if (strcmp(key, "WD") == 0) {
    g_wdEnabled = (atoi(val) != 0);
    sendAck("WD", g_wdEnabled ? "ON" : "OFF");
  } else if (strcmp(key, "ENCINV") == 0) {
    g_encInvertDir = (atoi(val) != 0);
    pid.reset(g_filteredRpm);
    sendAck("ENCINV", g_encInvertDir ? "1" : "0");
  } else if (strcmp(key, "CMD") == 0) {
    if (strcmp(val, "START") == 0) {
      startMotor();
      sendAck("CMD", "START");
    } else if (strcmp(val, "STOP") == 0) {
      stopMotorImmediate(false);
      sendAck("CMD", "STOP");
    } else if (strcmp(val, "ESTOP") == 0) {
      stopMotorImmediate(true);
      sendAck("CMD", "ESTOP");
    } else if (strcmp(val, "CLEARFAULT") == 0) {
      g_stallFault = false;
      g_estopLatched = false;
      g_stallTimerMs = 0;
      g_pwmCurrentCap = 255.0f;
      g_currentLimited = false;
      sendAck("CMD", "CLEARFAULT");
    } else if (strcmp(val, "RESET") == 0) {
      stopMotorImmediate(false);
      g_estopLatched = false;
      g_stallFault = false;
      noInterrupts();
      g_motorPulses = 0;
#if USE_DUE_HW_TIMER
      g_hwLatchedPulses = 0;
#endif
      interrupts();
      g_actualRpm = 0.0f;
      g_filteredRpm = 0.0f;
      g_haveWindowEdge = false;
      g_rampedSetpointRpm = g_targetSetpointRpm;
      g_sessionStartMs = millis();
      sendAck("CMD", "RESET");
    } else if (strcmp(val, "SYNC") == 0) {
      sendInfoBanner();
      sendTelemetryFrame(millis());
    }
  }
}

void pollSerialInput() {
  while (Serial.available() > 0) {
    const char ch = (char)Serial.read();
    if (ch == '\n' || ch == '\r') {
      if (g_rxIdx > 0) {
        g_rxBuf[g_rxIdx] = '\0';
        processSerialCommand(g_rxBuf);
        g_rxIdx = 0;
      }
    } else if (g_rxIdx < (RX_BUF_SIZE - 1)) {
      g_rxBuf[g_rxIdx++] = ch;
    } else {
      g_rxIdx = 0;
    }
  }
}

// ============================================================================
// INPUT LOKAL (LCD KEYPAD SHIELD + ROTARY ENCODER)
// ============================================================================

KeypadButton readKeypadButton() {
  const int adc = analogRead(PIN_KEYPAD_ADC);
  if (adc > KEY_NONE_MIN) return KEY_NONE;
  if (adc < KEY_RIGHT_MAX) return KEY_RIGHT;
  if (adc < KEY_UP_MAX) return KEY_UP;
  if (adc < KEY_DOWN_MAX) return KEY_DOWN;
  if (adc < KEY_LEFT_MAX) return KEY_LEFT;
  if (adc < KEY_SELECT_MAX) return KEY_SELECT;
  return KEY_NONE;
}

void applyLocalAdjustment(int16_t steps) {
  if (steps == 0) return;

  if (g_lcdPage == PAGE_MONITOR) {
    if (g_mode == MODE_CLOSED_PID) {
      g_targetSetpointRpm =
          constrain(g_targetSetpointRpm + (steps * SP_STEP_RPM), SP_MIN_RPM, SP_MAX_RPM);
      if (g_rampRateRpmPerSec <= 0.0f) {
        g_rampedSetpointRpm = g_targetSetpointRpm;
      }
    } else {
      g_manualPwm = constrain((int16_t)(g_manualPwm + (steps * PWM_STEP_MANUAL)),
                              (int16_t)PWM_MIN, (int16_t)PWM_MAX);
    }
  } else if (g_lcdPage == PAGE_PID_TUNE) {
    if (g_pidEditIndex == 0) {
      pid.setKp(constrain(pid.getKp() + (steps * 0.05f), 0.0f, 50.0f));
    } else if (g_pidEditIndex == 1) {
      pid.setKi(constrain(pid.getKi() + (steps * 0.05f), 0.0f, 50.0f));
    } else {
      pid.setKd(constrain(pid.getKd() + (steps * 0.01f), 0.0f, 20.0f));
    }
  } else if (g_lcdPage == PAGE_MODE) {
    const ControlMode nextMode = (g_mode == MODE_CLOSED_PID) ? MODE_OPEN_LOOP : MODE_CLOSED_PID;
    g_mode = nextMode;
    if (g_mode == MODE_CLOSED_PID) {
      pid.bumplessInit((float)g_currentPwm, g_filteredRpm,
                       computeFeedforwardPwm(g_rampedSetpointRpm), computeVoltageScale());
    } else {
      g_manualPwm = g_currentPwm;
    }
  }
}

void handleSelectAction() {
  if (g_lcdPage == PAGE_MONITOR || g_lcdPage == PAGE_MODE) {
    if (g_running) {
      stopMotorImmediate(false);
    } else {
      startMotor();
    }
  } else if (g_lcdPage == PAGE_PID_TUNE) {
    g_pidEditIndex = (g_pidEditIndex + 1) % 3;
  }
}

void pollLocalInputs(uint32_t nowMs) {
  int16_t rotDelta = 0;
  noInterrupts();
  rotDelta = g_rotaryDelta;
  g_rotaryDelta = 0;
  interrupts();

  if (rotDelta != 0) {
    applyLocalAdjustment(rotDelta);
  }

  const bool btnDown = (digitalRead(PIN_ROT_ENC_SW) == LOW);
  if (btnDown && !g_rotBtnPressed) {
    g_rotBtnPressed = true;
    g_rotBtnLongHandled = false;
    g_rotBtnPressStartMs = nowMs;
  } else if (btnDown && g_rotBtnPressed && !g_rotBtnLongHandled) {
    if ((nowMs - g_rotBtnPressStartMs) >= ROT_BTN_LONGPRESS_MS) {
      g_rotBtnLongHandled = true;
      stopMotorImmediate(true);
      sendAck("LOCAL", "ESTOP");
    }
  } else if (!btnDown && g_rotBtnPressed) {
    if (!g_rotBtnLongHandled && (nowMs - g_rotBtnPressStartMs) >= ROT_BTN_DEBOUNCE_MS) {
      handleSelectAction();
    }
    g_rotBtnPressed = false;
  }

  if ((nowMs - g_lastKeyMs) >= KEY_DEBOUNCE_MS) {
    const KeypadButton key = readKeypadButton();
    if (key != KEY_NONE) {
      g_lastKeyMs = nowMs;
      switch (key) {
        case KEY_UP:
          applyLocalAdjustment(1);
          break;
        case KEY_DOWN:
          applyLocalAdjustment(-1);
          break;
        case KEY_RIGHT:
          g_lcdPage = (LcdPage)((g_lcdPage + 1) % 3);
          break;
        case KEY_LEFT:
          g_lcdPage = (LcdPage)((g_lcdPage + 2) % 3);
          break;
        case KEY_SELECT:
          handleSelectAction();
          break;
        default:
          break;
      }
    }
  }
}

// ============================================================================
// TAMPILAN LCD 16x2 RESPONSIF (Tanpa lcd.clear() -> Zero Flicker)
// ============================================================================

void renderLcd() {
  char line0[17];
  char line1[17];
  char vStr[8];

  dtostrf(g_supplyVoltage, 4, 1, vStr);

  if (g_lcdPage == PAGE_MONITOR) {
    // Kode 2 kar: CL=Closed-Loop, OL=Open-Loop, ST=Stop, !!=E-STOP, FL=Stall Fault
    const char* badge = "ST";
    if (g_estopLatched) {
      badge = "!!";
    } else if (g_stallFault) {
      badge = "FL";
    } else if (g_linkLost) {
      badge = "LK";
    } else if (g_running) {
      badge = (g_mode == MODE_CLOSED_PID) ? "CL" : "OL";
    }

    if (g_currentPwm >= 0) {
      snprintf(line0, sizeof(line0), "PWM:%3d %sV %s", g_currentPwm, vStr, badge);
    } else {
      snprintf(line0, sizeof(line0), "PW:%-4d %sV %s", g_currentPwm, vStr, badge);
    }

    const int rpmInt = (int)lroundf(g_filteredRpm);
    if (g_mode == MODE_CLOSED_PID) {
      const float activeSp = (g_rampRateRpmPerSec > 0.0f) ? g_rampedSetpointRpm : g_targetSetpointRpm;
      const int spInt = (int)lroundf(activeSp);
      snprintf(line1, sizeof(line1), "RPM:%-4d SP:%-4d", rpmInt, spInt);
    } else {
      snprintf(line1, sizeof(line1), "RPM:%-4d OL:%-4d", rpmInt, g_manualPwm);
    }
  } else if (g_lcdPage == PAGE_PID_TUNE) {
    char kpS[7], kiS[7], kdS[7];
    dtostrf(pid.getKp(), 4, 2, kpS);
    dtostrf(pid.getKi(), 4, 2, kiS);
    dtostrf(pid.getKd(), 4, 2, kdS);

    snprintf(line0, sizeof(line0), "%cP:%s %cI:%s",
             (g_pidEditIndex == 0 ? '>' : ' '), kpS,
             (g_pidEditIndex == 1 ? '>' : ' '), kiS);
    snprintf(line1, sizeof(line1), "%cD:%s  [SEL]",
             (g_pidEditIndex == 2 ? '>' : ' '), kdS);
  } else {
    snprintf(line0, sizeof(line0), "MODE: %-10s",
             (g_mode == MODE_CLOSED_PID) ? "PID 2-DOF" : "OPEN LOOP");
    snprintf(line1, sizeof(line1), "RUN : %-10s",
             g_estopLatched ? "E-STOP!"
                            : (g_stallFault ? "STALL FLT" : (g_running ? "ACTIVE" : "STOPPED")));
  }

  for (uint8_t i = strlen(line0); i < 16; i++) line0[i] = ' ';
  for (uint8_t i = strlen(line1); i < 16; i++) line1[i] = ' ';
  line0[16] = '\0';
  line1[16] = '\0';

  lcd.setCursor(0, 0);
  lcd.print(line0);
  lcd.setCursor(0, 1);
  lcd.print(line1);
}

// ============================================================================
// STEP KONTROL REAL-TIME (Dipanggil setiap 50 ms oleh TC3 / millis)
// ============================================================================

void runControlStep(uint32_t nowMs, float dtSec, long pulses, uint32_t edgeUs) {
  // 1. Tiga estimator RPM bertanda (+ CW / - CCW) dari pulsa yang sama
  // a) Frekuensi: RPM = (N / PPR) * 60 / Ts. Resolusi 60 / (PPR * Ts) RPM, kasar di RPM rendah.
  g_rpmFreq = ((float)pulses / g_motorPpr) * (60.0f / dtSec);

  // b) M/T: N pulsa dibagi waktu antara tepi terakhir jendela ini dan jendela sebelumnya,
  //    sehingga jendela ukur selalu memuat pulsa utuh (tanpa galat +-1 hitungan).
  if (pulses != 0 && g_haveWindowEdge) {
    const uint32_t spanUs = edgeUs - g_prevWindowEdgeUs;
    g_rpmMt = (spanUs > 0) ? ((float)pulses * 60.0e6f) / (g_motorPpr * (float)spanUs) : g_rpmFreq;
  } else if (pulses != 0) {
    g_rpmMt = g_rpmFreq;
  } else {
    // Tidak ada tepi di jendela ini: tahan nilai terakhir, dibatasi oleh kecepatan
    // tertinggi yang masih mungkin (1 hitungan sejak tepi terakhir). Diam > 250 ms = 0.
    const uint32_t ageUs = micros() - g_prevWindowEdgeUs;
    if (!g_haveWindowEdge || ageUs > 250000UL) {
      g_rpmMt = 0.0f;
    } else {
      const float bound = 60.0e6f / (g_motorPpr * (float)ageUs);
      g_rpmMt = constrain(g_rpmMt, -bound, bound);
    }
  }
  if (pulses != 0) {
    g_prevWindowEdgeUs = edgeUs;
    g_haveWindowEdge = true;
  }

  // c) Periode: RPM = 60 / (T_siklus * PPR / tepi_per_siklus). Halus di RPM rendah.
  noInterrupts();
  const uint32_t cyclePeriodUs = g_cyclePeriodUs;
  const uint32_t cycleStartUs = g_cycleStartUs;
  const int8_t cycleDir = g_cycleDir;
  const uint32_t lastEdgeUs = g_lastEdgeUs;
  interrupts();
  const uint32_t nowUs = micros();
  const uint32_t cycleAgeUs = nowUs - cycleStartUs;
  if (cyclePeriodUs == 0 || (nowUs - lastEdgeUs) > 250000UL) {
    g_rpmPeriod = 0.0f;  // tidak ada tepi encoder selama 250 ms: dianggap diam
  } else {
    // jika siklus berjalan sudah lebih lama dari siklus terakhir, motor sedang melambat
    const uint32_t effUs = (cycleAgeUs > cyclePeriodUs) ? cycleAgeUs : cyclePeriodUs;
    g_rpmPeriod = (float)cycleDir * (60.0e6f * (float)EDGES_PER_CYCLE) / (g_motorPpr * (float)effUs);
  }

  const float rawRpm =
      (g_estimatorSel == 1) ? g_rpmPeriod : ((g_estimatorSel == 2) ? g_rpmMt : g_rpmFreq);
  g_actualRpm = rawRpm;
  g_filteredRpm = (RPM_EMA_ALPHA * g_actualRpm) + ((1.0f - RPM_EMA_ALPHA) * g_filteredRpm);
  if (fabsf(g_filteredRpm) < 0.35f && pulses == 0) {
    g_filteredRpm = 0.0f;
  }

  // 2. Update pembacaan tegangan supply 24V (A10) & arus motor ACS712 (A11)
  updateSupplyVoltage();
  updateMotorCurrent();

  // 3. Trapezoidal Ramp Slew-Rate Limiter untuk setpoint
  if (g_rampRateRpmPerSec > 0.0f) {
    const float maxStep = g_rampRateRpmPerSec * dtSec;
    const float diff = g_targetSetpointRpm - g_rampedSetpointRpm;
    if (fabsf(diff) <= maxStep) {
      g_rampedSetpointRpm = g_targetSetpointRpm;
    } else {
      g_rampedSetpointRpm += (diff > 0.0f) ? maxStep : -maxStep;
    }
  } else {
    g_rampedSetpointRpm = g_targetSetpointRpm;
  }

  // 4. Hitung perintah PWM kontinu (-255..+255 -> 12-bit 0..4095 di DUE)
  float desiredPwmFloat = 0.0f;
  if (!g_running || g_estopLatched || g_stallFault) {
    desiredPwmFloat = 0.0f;
    g_lastFfPwm = 0.0f;
    pid.reset(g_filteredRpm);
  } else if (g_mode == MODE_CLOSED_PID) {
    const float uFf = computeFeedforwardPwm(g_rampedSetpointRpm);
    const float vScale = computeVoltageScale();
    g_lastFfPwm = uFf;
    // Saat pembatas arus aktif, batas PWM efektif lebih kecil dari 255. PID harus tahu
    // batas itu agar integral tidak terus menumpuk (windup) selama arus dibatasi.
    const float outLimit = (g_currentLimitAmp > 0.05f) ? g_pwmCurrentCap : (float)PWM_MAX;
    pid.setOutputLimits(-outLimit, outLimit);
    desiredPwmFloat = pid.compute(g_rampedSetpointRpm, g_filteredRpm, dtSec, uFf, vScale);
  } else {
    g_lastFfPwm = 0.0f;
    desiredPwmFloat = (float)g_manualPwm;
  }

  // 5. Soft Current Limiter berbasis ACS712 (A11)
  if (g_running && !g_estopLatched && !g_stallFault && g_currentLimitAmp > 0.05f) {
    if (g_motorCurrentAmp > g_currentLimitAmp) {
      const float excessAmp = g_motorCurrentAmp - g_currentLimitAmp;
      g_pwmCurrentCap -= (CURRENT_LIMIT_DERATE_K * excessAmp);
      if (g_pwmCurrentCap < CURRENT_LIMIT_MIN_CAP) {
        g_pwmCurrentCap = CURRENT_LIMIT_MIN_CAP;
      }
      g_currentLimited = true;
    } else {
      g_pwmCurrentCap += CURRENT_LIMIT_RECOVER;
      if (g_pwmCurrentCap >= 255.0f) {
        g_pwmCurrentCap = 255.0f;
        g_currentLimited = false;
      } else {
        g_currentLimited = true;
      }
    }
    desiredPwmFloat = constrain(desiredPwmFloat, -g_pwmCurrentCap, g_pwmCurrentCap);
  } else {
    g_pwmCurrentCap = 255.0f;
    g_currentLimited = false;
  }

  // 6. Stall Fault Guard (PWM aktif / terbatasi arus tapi rotor macet > STALL_TIMEOUT_MS)
  if (g_running && !g_estopLatched && !g_stallFault) {
    const float absPwm = fabsf(desiredPwmFloat);
    if ((absPwm >= (float)STALL_PWM_THRESHOLD || g_currentLimited) && fabsf(g_filteredRpm) < STALL_RPM_THRESHOLD) {
      g_stallTimerMs += (uint32_t)(dtSec * 1000.0f + 0.5f);
      if (g_stallTimerMs >= STALL_TIMEOUT_MS) {
        g_stallFault = true;
        desiredPwmFloat = 0.0f;
        stopMotorImmediate(false);
        sendAck("FAULT", "STALL");
      }
    } else {
      g_stallTimerMs = 0;
    }
  } else {
    g_stallTimerMs = 0;
  }

  // 7. Terapkan PWM 12-bit halus ke driver IBT-2 & kirim frame telemetri real-time
  applyMotorPwmFloat(desiredPwmFloat);
  sendTelemetryFrame(nowMs);
}

// ============================================================================
// SETUP & LOOP UTAMA
// ============================================================================

void setup() {
  Serial.begin(SERIAL_BAUD_RATE);
#if DUE_HIGH_RES_IO
  analogReadResolution(12);
  analogWriteResolution(12);
#endif

  // Konfigurasi pin Motor Driver
  pinMode(PIN_MOTOR_PWM, OUTPUT);
  pinMode(PIN_MOTOR_IN1, OUTPUT);
#if MOTOR_DRIVER_MODE == 0
  pinMode(PIN_MOTOR_IN2, OUTPUT);
#endif
  applyMotorPwm(0);

  // Konfigurasi pin Encoder Motor & Rotary Encoder
  pinMode(PIN_MOTOR_ENC_A, INPUT_PULLUP);
  pinMode(PIN_MOTOR_ENC_B, INPUT_PULLUP);
  pinMode(PIN_ROT_ENC_CLK, INPUT_PULLUP);
  pinMode(PIN_ROT_ENC_DT, INPUT_PULLUP);
  pinMode(PIN_ROT_ENC_SW, INPUT_PULLUP);

  // Inisialisasi state awal quadrature 4x
  g_prevEncAB =
      ((digitalRead(PIN_MOTOR_ENC_A) ? 1 : 0) << 1) |
      (digitalRead(PIN_MOTOR_ENC_B) ? 1 : 0);

  // Pasang Hardware External Interrupts
#if MOTOR_ENC_QUADRATURE && (MOTOR_ENC_DECODE_MODE == 4)
  attachInterrupt(digitalPinToInterrupt(PIN_MOTOR_ENC_A), isrMotorEncoder, CHANGE);
  attachInterrupt(digitalPinToInterrupt(PIN_MOTOR_ENC_B), isrMotorEncoder, CHANGE);
#else
  attachInterrupt(digitalPinToInterrupt(PIN_MOTOR_ENC_A), isrMotorEncoder, RISING);
#endif
  attachInterrupt(digitalPinToInterrupt(PIN_ROT_ENC_CLK), isrRotaryEncoder, FALLING);

  // Inisialisasi LCD 16x2 & Backlight PWM (Pin 10 pada Modul PENS)
#if defined(PIN_LCD_BACKLIGHT)
  pinMode(PIN_LCD_BACKLIGHT, OUTPUT);
  analogWrite(PIN_LCD_BACKLIGHT, LCD_BACKLIGHT_PWM);
#endif
  lcd.begin(16, 2);
  lcd.setCursor(0, 0);
  lcd.print(F("PENS SPK PID v2 "));
  lcd.setCursor(0, 1);
  lcd.print(F("2-DOF + TC3 20Hz"));

  // Auto-kalibrasi zero-offset ACS712 & pre-sample tegangan saat motor diam (PWM = 0)
  float acsMvSum = 0.0f;
  for (uint8_t i = 0; i < 16; i++) {
    updateSupplyVoltage();
#if defined(PIN_CURRENT_ADC)
    acsMvSum += ((float)analogRead(PIN_CURRENT_ADC) * (ADC_VREF * 1000.0f)) / ADC_MAX_COUNTS;
#endif
    delay(8);
  }
#if defined(PIN_CURRENT_ADC)
  const float measuredZeroMv = acsMvSum / 16.0f;
  // Terima hasil auto-zero jika wajar (sekitar 0.8V - 2.9V), selain itu fallback ke default
  if (measuredZeroMv >= 800.0f && measuredZeroMv <= 2900.0f) {
    g_acsOffsetMv = measuredZeroMv;
  }
#endif
  g_motorCurrentAmp = 0.0f;

  g_sessionStartMs = millis();
  g_lastPidMs = g_sessionStartMs;
  g_lastLcdMs = g_sessionStartMs;

#if USE_DUE_HW_TIMER
  g_hwTickUs = micros();
  g_hwConsumedTickUs = g_hwTickUs;
  setupDueHardwareTimer20Hz();
#endif

  sendInfoBanner();
  renderLcd();
}

void loop() {
  const uint32_t nowMs = millis();

  // 1. Proses perintah masuk dari Dashboard (non-blocking)
  pollSerialInput();

  // 1b. Watchdog link: PC yang sudah pernah mengirim heartbeat lalu diam > LINK_TIMEOUT_MS
  //     dianggap terputus, motor dihentikan. Tidak aktif saat modul dipakai tanpa PC.
  if (g_wdEnabled && g_wdArmed && (millis() - g_lastHostMs) > LINK_TIMEOUT_MS) {
    g_wdArmed = false;
    if (g_running) {
      stopMotorImmediate(false);
      g_linkLost = true;
      sendAck("FAULT", "LINK");
    }
  }

  // 2. Proses input lokal (Rotary Encoder + Keypad Shield)
  pollLocalInputs(nowMs);

  // 3. Loop Kontrol PID & Akuisisi RPM Deterministik (Ts = 50 ms / 20 Hz)
#if USE_DUE_HW_TIMER
  if (g_hwTickReady) {
    noInterrupts();
    g_hwTickReady = false;
    const long pulses = g_hwLatchedPulses;
    g_hwLatchedPulses = 0;
    const uint32_t edgeUs = g_hwLatchedEdgeUs;
    const uint32_t tickUs = g_hwTickUs;
    interrupts();
    // dt = selang antar tick yang benar-benar diproses (aman terhadap wrap micros())
    const uint32_t dtUs = tickUs - g_hwConsumedTickUs;
    g_hwConsumedTickUs = tickUs;

    float dtSec = (float)dtUs / 1000000.0f;
    if (dtSec < 0.005f || dtSec > 0.25f) {
      dtSec = (float)PID_SAMPLE_TIME_MS / 1000.0f;
    }
    runControlStep(nowMs, dtSec, pulses, edgeUs);
  }
#else
  if ((nowMs - g_lastPidMs) >= PID_SAMPLE_TIME_MS) {
    const uint32_t elapsedMs = nowMs - g_lastPidMs;
    g_lastPidMs = nowMs;
    const float dtSec = (float)elapsedMs / 1000.0f;

    long pulses = 0;
    noInterrupts();
    pulses = g_motorPulses;
    g_motorPulses = 0;
    const uint32_t edgeUs = g_lastEdgeUs;
    interrupts();

    runControlStep(nowMs, dtSec, pulses, edgeUs);
  }
#endif

  // 4. Refresh LCD 16x2 secara periodik (non-blocking)
  if ((nowMs - g_lastLcdMs) >= LCD_REFRESH_MS) {
    g_lastLcdMs = nowMs;
    renderLcd();
  }
}
