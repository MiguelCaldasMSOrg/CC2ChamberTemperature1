/*
  Chamber heater controller
  Display/MCU board: Waveshare ESP32-S3-Touch-LCD-3.5 (ESP32-S3R8, ST7796 320x480, FT6336 touch)
  Load switch: hybrid relay + triac
  =====================================================================================

  Wiring to the Waveshare board's 32-pin header J8 (Rev1 numbering; verify Rev2 rows):
     J8-2   VBUS    <- control-board TPS2121 OUT via J7.1 (Rev2: J8-1)
     J8-3   GND
     J8-31  3V3     -> MAX31865 module VIN
     J8-16  GPIO17  -> RELAY     (R7 1k -> Q3 base; R8 10k pull-down)
     J8-18  GPIO18  -> HEARTBEAT (500 Hz square wave -> charge pump -> Q1 -> triac opto)
     J8-9   GPIO39  -> MAX31865 CLK   (hardware SPI, SPI3/HSPI host)
     J8-11  GPIO40  -> MAX31865 SDI
     J8-13  GPIO41  <- MAX31865 SDO
     J8-15  GPIO42  -> MAX31865 CS
     J8-29  GND
  GPIO47 reads mux source status; GPIO48 senses PSU presence through a 100k/120k divider.
  GPIO47 maps to J8-25 on Waveshare Rev1 and J8-22 on Rev2; GPIO48 maps to
  J8-27 on Rev1 and J8-24 on Rev2. The cable uses signal names, not row order.
  Free header GPIOs (camera not fitted): 21, 38. Do not use 45/46 (strapping pins).
  Connect an ordinary host cable to the enclosure's panel USB-C sink. Its
  internal data link to the Waveshare USB-C port omits VBUS; mux OUT supplies
  board VBUS through J7.1. Do not bypass this path at the board connector.
  GPIO48 fails closed to USB-only when the PSU divider is absent; GPIO47 is the
  mux status. Firmware dims the display and disables heating and Wi-Fi.
  BLE advertising stops on a runtime PSU loss, but the NimBLE
  controller remains initialized. Current and hot-plug behavior are unmeasured.
  USB-only operation assumes actual board demand below the published 500mA
  requirement and a host that tolerates more than 100mA before enumeration;
  neither assumption is measured. The switch limit is 387-491mA, so higher
  startup demand may prevent USB-only operation.
  Wi-Fi HTTPS requires locally provisioned credentials; BLE UART control requires
  authenticated LE Secure Connections and local touchscreen passkey pairing.
  A slow client can occupy HTTPS capacity; socket timeouts are not an absolute
  session deadline. Radio work is separate from the loop but can contend for CPU.
  No battery is fitted: firmware disables PMIC battery charging and fuel gauge,
  and configures TS as a non-battery input. Input power margin is not guaranteed.
  Logs include UTC only while a recent SNTP sync remains valid. SD and SNTP
  run in core-1 workers; set WAVESHARE_BOARD_REVISION to 1 or 2 (default 2).

  On-board, fixed (not on the header):
     LCD ST7796 on SPI: SCK 5, MOSI 1, MISO 2, DC 3, no CS, reset = TCA9554 EXIO1, backlight GPIO6
     Internal I2C SDA 8 / SCL 7: FT6336 touch 0x38, TCA9554 0x20, AXP2101 0x34, PCF85063 0x51,
                                 QMI8658 0x6B, ES8311
     ES8311 alarm output: I2S MCLK 12, BCLK 13, LRCK 15, data out 16
     microSD, SD_MMC 1-bit: CLK 11, CMD 10, D0 9  (confirm against Waveshare example 07_sd_card_test)

  Arduino IDE (as recommended by Waveshare): ESP32S3 Dev Module, Flash 16MB, PSRAM OPI PSRAM,
  Flash Mode QIO, Partition 16M Flash (3MB APP/9.9MB FATFS), USB Mode Hardware CDC and JTAG,
  USB CDC On Boot Enabled. Arduino-ESP32 core 3.x.
  Libraries: GFX Library for Arduino 1.7.0 and LVGL 9.3.0.

  Safety status:
   - The heartbeat interlock is not proven single-fault tolerant or to have a bounded shutdown time.
   - Relay feedback, independent protection and the thermal limiter remain unverified.
   - Radio initialization targets core 1 for Wi-Fi, NimBLE host and Bluetooth
     controller; their actual task affinity is reported when tasks start.
     Other radio-related tasks, timer dispatch and priority-3 I/O can share core 0.
     Heartbeat jitter and shutdown timing are unmeasured.
   - The timer targets 500Hz and requires fresh loop (<500ms) and I/O (<20ms)
     progress. These are design settings, not physical shutdown guarantees.
   - MAX31865 timing assumes a PT1000, nominal 4.3k reference, correct 3-wire
     wiring and an external input-filter time constant no greater than 1ms.
   - Do not energise the mains design before qualified review and remediation.
*/

#include <Arduino.h>
#include <SPI.h>
#include <Wire.h>
#include <FS.h>
#include <SD_MMC.h>
#include <Preferences.h>
#include <esp_task_wdt.h>
#include <esp_timer.h>
#include <driver/gpio.h>
#include <mbedtls/platform_util.h>
#include <Arduino_GFX_Library.h>
#include <lvgl.h>
#include "AlarmAudio.h"
#include "RemoteBridge.h"
#include "Heartbeat.h"
#include "Max31865Cycle.h"
#include "RadioPlacement.h"
#include "BatteryFreePmic.h"
#include "PowerSourceGate.h"
#include "ControllerSnapshot.h"
#include "ControllerHistory.h"
#include "I2cMutexGuard.h"
#include "WifiService.h"
#include "ProvisionHex.h"
#include "BleService.h"
#include "TimeService.h"
#include "SdLogger.h"
#ifndef WAVESHARE_BOARD_REVISION
#define WAVESHARE_BOARD_REVISION 2
#endif
#if WAVESHARE_BOARD_REVISION != 1 && WAVESHARE_BOARD_REVISION != 2
#error "WAVESHARE_BOARD_REVISION must be 1 or 2"
#endif

// ================================================================ pins / addresses
constexpr int PIN_RELAY = 17;
constexpr int PIN_HB = 18;
constexpr int RTD_SCK = 39;
constexpr int RTD_MOSI = 40;
constexpr int RTD_MISO = 41;
constexpr int RTD_CS = 42;
constexpr int I2C_SDA = 8;
constexpr int I2C_SCL = 7;
constexpr int LCD_SCK = 5;
constexpr int LCD_MOSI = 1;
constexpr int LCD_MISO = 2;
constexpr int LCD_DC = 3;
constexpr int LCD_BL = 6;
constexpr int USB_POWER_STATUS_PIN = 47;
constexpr int PSU_PRESENCE_PIN = 48;
constexpr int SD_CLK = 11;
constexpr int SD_CMD = 10;
constexpr int SD_D0 = 9;
constexpr uint8_t TP_ADDR = 0x38;
constexpr uint8_t EXP_ADDR = 0x20;
constexpr uint8_t EXP_LCD_RST = 1; // TCA9554 EXIO1

// Touch orientation for the landscape UI (rotation 1). Flip these if touches land wrongly.
constexpr bool TP_SWAP_XY = true;
constexpr bool TP_INV_X = false;
constexpr bool TP_INV_Y = true;
constexpr int SCR_W = 480;
constexpr int SCR_H = 320;

// ================================================================ sensor / limits / timing
constexpr float RREF = 4300.0f; // nominal reference resistor; measure before calibration
constexpr float R0 = 1000.0f;   // PT1000
constexpr float SET_MIN = 20.0f;
constexpr float SET_MAX = 90.0f;
constexpr float T_TRIP = 95.0f; // software trip; TCO1 is not yet qualified
constexpr float T_PLAUS_LO = -20.0f;
constexpr float T_PLAUS_HI = 150.0f;

constexpr uint32_t SAMPLE_MS = 1000;
constexpr uint32_t UI_MS = 250;
constexpr uint32_t LOG_MS = 10000;
constexpr uint32_t WDT_TIMEOUT_S = 8;
constexpr uint32_t HISTORY_MS = 10000;
constexpr uint32_t HB_HALF_US = 1000; // nominal 500Hz square wave
constexpr uint32_t WINDOW_MS = 20000;
constexpr uint32_t MIN_ON_MS = 1000;
constexpr uint32_t TRIAC_LEAD_MS = 60;
constexpr uint32_t RELAY_RELEASE_MS = 60;
constexpr uint32_t TRIAC_ONLY_MAX_MS = 500;
constexpr float RUNAWAY_DUTY = 0.80f;
constexpr float RUNAWAY_MIN_RISE = 2.0f;
constexpr uint32_t RUNAWAY_PERIOD_MS = 10UL * 60UL * 1000UL;

// ================================================================ objects / state
Arduino_DataBus* lcdBus = new Arduino_ESP32SPI(LCD_DC, GFX_NOT_DEFINED, LCD_SCK, LCD_MOSI, LCD_MISO, FSPI);
Arduino_GFX* gfx = new Arduino_ST7796(lcdBus, GFX_NOT_DEFINED, 1 /* rotation: landscape */, true /* IPS */, 320, 480);
SPIClass rtdSpi(HSPI); // second SPI host, owned by the io task only
const SPISettings RTD_SPI(1000000, MSBFIRST, SPI_MODE1);
Preferences prefs;

struct Pid {
  float kp = 8.0f;
  float ki = 0.02f;
  float kd = 0.0f;
  float integ = 0.0f;
  float lastT = NAN;
} pid;
enum class Fault : uint8_t { NONE, SENSOR, OVERTEMP, RUNAWAY, SWITCH, SYSTEM };
enum class TouchStatus : uint8_t { ERROR, RELEASED, PRESSED };
enum class UiPage : uint8_t { HOME, HISTORY, SETTINGS };
enum class UiCommand : uint8_t { SETPOINT_DOWN, SETPOINT_UP, START_STOP_RESET, PAIR, KP_DOWN, KP_UP, KI_DOWN, KI_UP };

float setpoint = 45.0f;
float tempC = NAN;
float duty = 0.0f;
bool enabled = false;
bool usbOnlyPower = true;
TimeService timeService;
SdLogger sdLogger;
AlarmAudio alarmAudio;
ControllerSnapshotStore controllerSnapshot;
ControllerHistory controllerHistory;
SemaphoreHandle_t i2cBusMutex = nullptr;
SemaphoreHandle_t historyMutex = nullptr;
portMUX_TYPE uiNoticeLock = portMUX_INITIALIZER_UNLOCKED;
QueueHandle_t uiCommandQueue = nullptr;
char uiNotice[48] = {};
bool settingsDirty = false;
Fault fault = Fault::NONE;
uint32_t windowStart = 0;
uint32_t lastLog = 0;
uint8_t sensorErrCount = 0;
bool sensorValid = false;
float lastValidTempC = NAN;
uint32_t lastValidSensorMs = 0;
uint32_t runawayT0 = 0;
float runawayStartT = NAN;
bool runawayArmed = false;

// loop() publishes demand and freshness here; the timer consumes a coherent
// view so stale controller or sensor progress forces the hardware drive low.
volatile bool wantHeat = false; // heartbeat on (= triac opto on)
volatile bool wantRelay = false;
volatile uint32_t loopAliveMs = 0;
uint32_t ioAliveMs = 0;
bool loopSeen = false;
bool ioSeen = false;
bool healthTimeoutPending = false;
portMUX_TYPE outputLock = portMUX_INITIALIZER_UNLOCKED;
Heartbeat heartbeat;
esp_timer_handle_t heartbeatTimer = nullptr;
bool heartbeatTimerRunning = false;
volatile float rtdOhm = NAN;
volatile uint8_t rtdFaultReg = 0;
volatile bool rtdFaultBit = false;
portMUX_TYPE sensorLock = portMUX_INITIALIZER_UNLOCKED;
bool rtdPending = false;
volatile bool systemFailure = false;
bool loopWdtRegistered = false;

void markLoopAlive(uint32_t now) {
  portENTER_CRITICAL(&outputLock);
  loopAliveMs = now;
  loopSeen = true;
  portEXIT_CRITICAL(&outputLock);
}

void setHeatDemand(bool value) {
  portENTER_CRITICAL(&outputLock);
  wantHeat = value;
  if (!value) {
    gpio_set_level(static_cast<gpio_num_t>(PIN_HB), 0);
    gpio_set_level(static_cast<gpio_num_t>(PIN_RELAY), 0);
  }
  portEXIT_CRITICAL(&outputLock);
}

void setRelayDemand(bool value) {
  portENTER_CRITICAL(&outputLock);
  wantRelay = value;
  if (!value) {
    gpio_set_level(static_cast<gpio_num_t>(PIN_RELAY), 0);
  }
  portEXIT_CRITICAL(&outputLock);
}

void heartbeatCallback(void*) {
  portENTER_CRITICAL(&outputLock);
  const uint64_t now = static_cast<uint64_t>(esp_timer_get_time());
  const uint32_t nowMs = static_cast<uint32_t>(now / 1000);
  if (wantHeat && (!loopSeen || !ioSeen || nowMs - loopAliveMs >= 500 || nowMs - ioAliveMs >= 20)) {
    systemFailure = true;
    healthTimeoutPending = true;
    wantHeat = false;
    wantRelay = false;
  }
  const Heartbeat::Output output = heartbeat.update(now, loopAliveMs, loopSeen, ioAliveMs, ioSeen, wantHeat, wantRelay, systemFailure);
  gpio_set_level(static_cast<gpio_num_t>(PIN_HB), output.heartbeat);
  gpio_set_level(static_cast<gpio_num_t>(PIN_RELAY), output.relay);
  portEXIT_CRITICAL(&outputLock);
}

void failSystem(const char* operation, esp_err_t error) {
  portENTER_CRITICAL(&outputLock);
  systemFailure = true;
  wantRelay = false;
  wantHeat = false;
  const bool stopTimer = heartbeatTimerRunning;
  heartbeatTimerRunning = false;
  gpio_set_level(static_cast<gpio_num_t>(PIN_RELAY), 0);
  gpio_set_level(static_cast<gpio_num_t>(PIN_HB), 0);
  portEXIT_CRITICAL(&outputLock);
  if (stopTimer) {
    const esp_err_t stopError = esp_timer_stop(heartbeatTimer);
    if (stopError != ESP_OK) {
      Serial.printf("ERROR: heartbeat timer stop (%s)\n", esp_err_to_name(stopError));
    }
  }
  Serial.printf("ERROR: %s (%s); heating disabled\n", operation, esp_err_to_name(error));
}

// ================================================================ MAX31865 (hardware SPI, io task)
void maxWrite(uint8_t reg, uint8_t v) {
  rtdSpi.beginTransaction(RTD_SPI);
  digitalWrite(RTD_CS, LOW);
  rtdSpi.transfer(reg | 0x80);
  rtdSpi.transfer(v);
  digitalWrite(RTD_CS, HIGH);
  rtdSpi.endTransaction();
}

uint8_t maxRead(uint8_t reg) {
  rtdSpi.beginTransaction(RTD_SPI);
  digitalWrite(RTD_CS, LOW);
  rtdSpi.transfer(reg & 0x7F);
  uint8_t v = rtdSpi.transfer(0xFF);
  digitalWrite(RTD_CS, HIGH);
  rtdSpi.endTransaction();
  return v;
}

uint16_t maxRead16(uint8_t reg) {
  rtdSpi.beginTransaction(RTD_SPI);
  digitalWrite(RTD_CS, LOW);
  rtdSpi.transfer(reg & 0x7F);
  uint16_t v = rtdSpi.transfer(0xFF) << 8;
  v |= rtdSpi.transfer(0xFF);
  digitalWrite(RTD_CS, HIGH);
  rtdSpi.endTransaction();
  return v;
}

struct SensorHardware {
  void write(uint8_t reg, uint8_t value) {
    maxWrite(reg, value);
  }

  uint8_t read(uint8_t reg) {
    return maxRead(reg);
  }

  uint16_t read16(uint8_t reg) {
    return maxRead16(reg);
  }

  bool pending() {
    portENTER_CRITICAL(&sensorLock);
    const bool result = rtdPending;
    portEXIT_CRITICAL(&sensorLock);
    return result;
  }

  void publish(uint16_t raw, uint8_t faultStatus) {
    portENTER_CRITICAL(&sensorLock);
    const bool occupied = rtdPending;
    if (!occupied) {
      rtdFaultBit = raw & 1;
      rtdFaultReg = faultStatus;
      rtdOhm = (float)(raw >> 1) * RREF / 32768.0f;
      rtdPending = true;
    }
    portEXIT_CRITICAL(&sensorLock);
    if (occupied) {
      failSystem("sensor publication collision", ESP_ERR_INVALID_STATE);
    }
  }
};

// ================================================================ io task (core 0)
// Owns MAX31865; the supervised timer owns the heartbeat and relay outputs.
// Sensor transfers are staged instead of waiting for a complete conversion, so
// this worker can continue refreshing its supervision timestamp.
void ioTask(void*) {
  esp_err_t err = esp_task_wdt_add(NULL);
  if (err != ESP_OK) {
    failSystem("I/O watchdog registration", err);
    vTaskDelete(NULL);
    return;
  }
  Max31865Cycle cycle(millis());
  SensorHardware sensor;
  for (;;) {
    err = esp_task_wdt_reset();
    if (err != ESP_OK) {
      failSystem("I/O watchdog reset", err);
      vTaskDelete(NULL);
      return;
    }
    const uint32_t now = millis();
    portENTER_CRITICAL(&outputLock);
    ioAliveMs = now;
    ioSeen = true;
    portEXIT_CRITICAL(&outputLock);

    cycle.tick(now, sensor);
    vTaskDelay(1);
  }
}

// PT1000 resistance -> temperature (Callendar-Van Dusen, T >= 0 degC branch)
float rtdToC(float r) {
  const float A = 3.9083e-3f;
  const float B = -5.775e-7f;
  const float disc = A * A - 4.0f * B * (1.0f - r / R0);
  if (disc < 0) {
    return NAN;
  }
  return (-A + sqrtf(disc)) / (2.0f * B);
}

// ================================================================ load switch sequencing
// ON : triac (heartbeat) -> wait TRIAC_LEAD_MS -> relay.   OFF: relay -> wait -> triac.
// The intended relay return passes through Q1; single-fault operation is not established.
// Timing checks bound commanded transitions only; they cannot confirm that a
// relay contact physically moved or that the triac stopped conducting.
enum class Sw : uint8_t { OFF, STARTING, ON, RELEASING };
Sw swState = Sw::OFF;
uint32_t swT0 = 0;
bool loadIsOn = false;

void loadForceOff() {
  setRelayDemand(false);
  if (swState != Sw::OFF) {
    const uint32_t t = millis();
    while (millis() - t < RELAY_RELEASE_MS) {
      markLoopAlive(millis());
      delay(5);
    }
  }
  setHeatDemand(false);
  swState = Sw::OFF;
  loadIsOn = false;
}

void loadUpdate(bool want) {
  const uint32_t now = millis();
  if ((swState == Sw::STARTING || swState == Sw::RELEASING) && now - swT0 > TRIAC_ONLY_MAX_MS) {
    setRelayDemand(false);
    setHeatDemand(false);
    swState = Sw::OFF;
    loadIsOn = false;
    if (fault == Fault::NONE) {
      fault = Fault::SWITCH;
    }
    return;
  }
  switch (swState) {
    case Sw::OFF:
      if (want) {
        setHeatDemand(true);
        swT0 = now;
        swState = Sw::STARTING;
      }
      break;
    case Sw::STARTING:
      if (!want) {
        setHeatDemand(false);
        swState = Sw::OFF;
      } else if (now - swT0 >= TRIAC_LEAD_MS) {
        setRelayDemand(true);
        swState = Sw::ON;
      }
      break;
    case Sw::ON:
      if (!want) {
        setRelayDemand(false);
        swT0 = now;
        swState = Sw::RELEASING;
      }
      break;
    case Sw::RELEASING:
      if (want) {
        setRelayDemand(true);
        swState = Sw::ON;
      } else if (now - swT0 >= RELAY_RELEASE_MS) {
        setHeatDemand(false);
        swState = Sw::OFF;
      }
      break;
  }
  loadIsOn = swState != Sw::OFF;
}

const char* loadText() {
  return swState == Sw::ON ? "(relay)" : (swState == Sw::OFF ? "" : "(triac)");
}

// ================================================================ board peripherals (I2C, loop side)
struct PmicBus {
  SemaphoreHandle_t mutex;

  int read(uint8_t reg) {
    I2cMutexGuard guard(mutex, pdMS_TO_TICKS(20));
    if (!guard.locked()) {
      return -1;
    }
    Wire.beginTransmission(BatteryFreePmic::address);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0 || Wire.requestFrom((int)BatteryFreePmic::address, 1) != 1) {
      return -1;
    }
    return Wire.read();
  }

  bool write(uint8_t reg, uint8_t value) {
    I2cMutexGuard guard(mutex, pdMS_TO_TICKS(20));
    if (!guard.locked()) {
      return false;
    }
    Wire.beginTransmission(BatteryFreePmic::address);
    Wire.write(reg);
    Wire.write(value);
    return Wire.endTransmission() == 0;
  }
};

bool expWrite(uint8_t reg, uint8_t v) {
  I2cMutexGuard guard(i2cBusMutex, pdMS_TO_TICKS(20));
  if (!guard.locked()) {
    return false;
  }
  Wire.beginTransmission(EXP_ADDR);
  Wire.write(reg);
  Wire.write(v);
  return Wire.endTransmission() == 0;
}

int expRead(uint8_t reg) {
  I2cMutexGuard guard(i2cBusMutex, pdMS_TO_TICKS(20));
  if (!guard.locked()) {
    return -1;
  }
  Wire.beginTransmission(EXP_ADDR);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0 || Wire.requestFrom((int)EXP_ADDR, 1) != 1) {
    return -1;
  }
  return Wire.read();
}

// Pulse the LCD reset line (TCA9554 EXIO1) without disturbing the other expander pins.
bool lcdHardReset() {
  const int out = expRead(0x01);
  const int cfg = expRead(0x03);
  if (out < 0 || cfg < 0) {
    return false;
  }
  const uint8_t m = 1 << EXP_LCD_RST;
  expWrite(0x01, out | m);
  expWrite(0x03, cfg & ~m);
  delay(10);
  expWrite(0x01, (out | m) & ~m);
  delay(20);
  expWrite(0x01, out | m);
  delay(120);
  return true;
}

bool tpPresent = false;

void touchBegin() {
  I2cMutexGuard guard(i2cBusMutex, pdMS_TO_TICKS(20));
  if (!guard.locked()) {
    tpPresent = false;
    return;
  }
  Wire.beginTransmission(TP_ADDR);
  tpPresent = (Wire.endTransmission() == 0);
}

// FT6336: 0x02 TD_STATUS, 0x03..0x06 P1_XH, P1_XL, P1_YH, P1_YL (native portrait 320x480)
TouchStatus touchRead(int16_t& x, int16_t& y) {
  if (!tpPresent) {
    return TouchStatus::ERROR;
  }
  I2cMutexGuard guard(i2cBusMutex, pdMS_TO_TICKS(20));
  if (!guard.locked()) {
    return TouchStatus::ERROR;
  }
  Wire.beginTransmission(TP_ADDR);
  Wire.write(0x02);
  if (Wire.endTransmission(false) != 0) {
    return TouchStatus::ERROR;
  }
  if (Wire.requestFrom((int)TP_ADDR, 5) != 5) {
    return TouchStatus::ERROR;
  }
  uint8_t b[5];
  for (auto& v: b) {
    v = Wire.read();
  }
  if ((b[0] & 0x0F) == 0) {
    return TouchStatus::RELEASED;
  }
  if ((b[0] & 0x0F) > 2) {
    return TouchStatus::ERROR;
  }
  const int16_t rx = ((b[1] & 0x0F) << 8) | b[2];
  const int16_t ry = ((b[3] & 0x0F) << 8) | b[4];
  int16_t sx = TP_SWAP_XY ? ry : rx;
  int16_t sy = TP_SWAP_XY ? rx : ry;
  if (TP_INV_X) {
    sx = (SCR_W - 1) - sx;
  }
  if (TP_INV_Y) {
    sy = (SCR_H - 1) - sy;
  }
  x = constrain(sx, 0, SCR_W - 1);
  y = constrain(sy, 0, SCR_H - 1);
  return TouchStatus::PRESSED;
}

// ================================================================ control
float pidStep(float t, float dt) {
  const float err = setpoint - t;
  float d = 0.0f;
  if (!isnan(pid.lastT)) {
    d = -(t - pid.lastT) / dt;
  }
  pid.lastT = t;
  const float p = pid.kp * err;
  float out = p + pid.integ + pid.kd * d;
  const bool satHi = out >= 100.0f && err > 0;
  const bool satLo = out <= 0.0f && err < 0;
  if (!satHi && !satLo) {
    pid.integ += pid.ki * err * dt;
    pid.integ = constrain(pid.integ, 0.0f, 100.0f);
  }
  out = p + pid.integ + pid.kd * d;
  return constrain(out, 0.0f, 100.0f) / 100.0f;
}

bool windowOutput(uint32_t now) {
  if (now - windowStart >= WINDOW_MS) {
    windowStart += WINDOW_MS * ((now - windowStart) / WINDOW_MS);
  }
  uint32_t onMs = (uint32_t)(duty * WINDOW_MS);
  if (onMs < MIN_ON_MS) {
    onMs = 0;
  }
  if (onMs > WINDOW_MS - MIN_ON_MS) {
    onMs = WINDOW_MS;
  }
  return (now - windowStart) < onMs;
}

void checkRunaway(uint32_t now) {
  if (!enabled || duty < RUNAWAY_DUTY || isnan(tempC)) {
    runawayArmed = false;
    return;
  }
  if (!runawayArmed) {
    runawayArmed = true;
    runawayT0 = now;
    runawayStartT = tempC;
    return;
  }
  if (now - runawayT0 >= RUNAWAY_PERIOD_MS) {
    if (tempC - runawayStartT < RUNAWAY_MIN_RISE) {
      fault = Fault::RUNAWAY;
    }
    runawayT0 = now;
    runawayStartT = tempC;
  }
}

void takeSample(float ohm, bool fbit, uint8_t freg) {
  const float t = rtdToC(ohm);
  if (fbit || freg) {
    sensorValid = false;
    sensorErrCount = 3;
    if (fault == Fault::NONE) {
      fault = Fault::SENSOR;
    }
    tempC = NAN;
    return;
  }
  if (isnan(t) || t < T_PLAUS_LO || t > T_PLAUS_HI) {
    sensorValid = false;
    if (++sensorErrCount >= 3) {
      if (fault == Fault::NONE) {
        fault = Fault::SENSOR;
      }
      tempC = NAN;
    }
    return;
  }
  sensorErrCount = 0;
  sensorValid = true;
  lastValidTempC = t;
  lastValidSensorMs = millis();
  if (t >= T_TRIP && fault == Fault::NONE) {
    fault = Fault::OVERTEMP;
  }
  tempC = isnan(tempC) ? t : (0.7f * tempC + 0.3f * t);
}

// ================================================================ persistence / SD log
void loadSettings() {
  prefs.begin("chamber", true);
  setpoint = prefs.getFloat("set", 45.0f);
  pid.kp = prefs.getFloat("kp", pid.kp);
  pid.ki = prefs.getFloat("ki", pid.ki);
  pid.kd = prefs.getFloat("kd", pid.kd);
  prefs.end();
  setpoint = constrain(setpoint, SET_MIN, SET_MAX);
  pid.kp = constrain(pid.kp, 0.5f, 16.0f);
  pid.ki = constrain(pid.ki, 0.005f, 0.1f);
}

bool setSetpoint(float value) {
  if (!isfinite(value) || value < SET_MIN || value > SET_MAX) {
    return false;
  }
  if (setpoint != value) {
    setpoint = value;
    settingsDirty = true;
  }
  return true;
}

bool adjustPidGain(bool proportional, float delta) {
  if (enabled || loadIsOn || swState != Sw::OFF) {
    return false;
  }
  float& gain = proportional ? pid.kp : pid.ki;
  const float step = proportional ? 0.5f : 0.005f;
  const float minimum = proportional ? 0.5f : 0.005f;
  const float maximum = proportional ? 16.0f : 0.1f;
  const float next = constrain(gain + (delta < 0.0f ? -step : step), minimum, maximum);
  if (next == gain) {
    return false;
  }
  gain = next;
  pid.integ = 0.0f;
  pid.lastT = NAN;
  settingsDirty = true;
  return true;
}

void persistSettingsIfSafe(uint32_t now) {
  static uint32_t lastAttempt = 0;
  static bool attempted = false;
  if (!settingsDirty || enabled || loadIsOn || swState != Sw::OFF || (attempted && now - lastAttempt < 5000)) {
    return;
  }
  attempted = true;
  lastAttempt = now;
  if (!prefs.begin("chamber", false)) {
    Serial.println("ERROR: setpoint storage unavailable");
    return;
  }
  const size_t setWritten = prefs.putFloat("set", setpoint);
  const size_t kpWritten = prefs.putFloat("kp", pid.kp);
  const size_t kiWritten = prefs.putFloat("ki", pid.ki);
  prefs.end();
  if (setWritten == sizeof(float) && kpWritten == sizeof(float) && kiWritten == sizeof(float)) {
    settingsDirty = false;
  } else {
    Serial.println("ERROR: setpoint storage failed");
  }
}

bool sensorReady(uint32_t now) {
  return sensorValid && now - lastValidSensorMs <= 5000 && isfinite(tempC) && isfinite(lastValidTempC) && tempC < T_TRIP - 5.0f && lastValidTempC < T_TRIP - 5.0f;
}

bool requestStart() {
  if (usbOnlyPower || systemFailure || fault != Fault::NONE || !sensorReady(millis())) {
    return false;
  }
  if (!enabled) {
    enabled = true;
    pid.integ = 0;
    pid.lastT = NAN;
    runawayArmed = false;
    windowStart = millis();
  }
  return true;
}

void requestStop() {
  enabled = false;
  duty = 0.0f;
  pid.integ = 0;
  pid.lastT = NAN;
  runawayArmed = false;
}

bool requestReset() {
  if (systemFailure || fault == Fault::NONE || fault == Fault::SYSTEM || !sensorReady(millis())) {
    return false;
  }
  requestStop();
  fault = Fault::NONE;
  sensorErrCount = 0;
  return true;
}

void sdBegin() {
#if WAVESHARE_BOARD_REVISION == 1
  const int out = expRead(0x01);
  const int cfg = expRead(0x03);
  if (out < 0 || cfg < 0 || !expWrite(0x01, out | (1 << 3)) || !expWrite(0x03, cfg & ~(1 << 3))) {
    Serial.println("ERROR: SD chip-select configuration failed");
    return;
  }
#endif
  if (!sdLogger.begin(SD_CLK, SD_CMD, SD_D0)) {
    Serial.println("ERROR: SD worker creation failed");
  }
}

void sdLog(uint64_t uptimeMs) {
  if (!sdLogger.ready()) {
    return;
  }
  char utc[21];
  timeService.utc(utc);
  char line[128];
  const int length = snprintf(line, sizeof(line), "%llu,%s,%.2f,%.1f,%.3f,%d,%d", static_cast<unsigned long long>(uptimeMs), utc, tempC, setpoint, duty, (int)loadIsOn, (int)fault);
  if (length < 0 || static_cast<size_t>(length) >= sizeof(line) || !sdLogger.append(line)) {
    Serial.println("ERROR: SD log queue full or invalid");
  }
}

// ================================================================ UI (480x320 landscape)
RemoteBridge remoteBridge;
BleService bleService(remoteBridge);
WifiService wifiService(remoteBridge, controllerSnapshot);
ProvisionHex provisionHex;
bool provisioningInput = false;
bool wifiInfoVisible = false;
uint32_t wifiInfoShownAt = 0;
lv_display_t* uiDisplay = nullptr;
lv_obj_t* uiTemperature = nullptr;
lv_obj_t* uiSetpoint = nullptr;
lv_obj_t* uiDuty = nullptr;
lv_obj_t* uiState = nullptr;
lv_obj_t* uiPower = nullptr;
lv_obj_t* uiPairStatus = nullptr;
lv_obj_t* uiSdStatus = nullptr;
lv_obj_t* uiRunButton = nullptr;
lv_obj_t* uiRunLabel = nullptr;
lv_obj_t* uiHistoryPanel = nullptr;
lv_obj_t* uiSettingsPanel = nullptr;
lv_obj_t* uiInfoPanel = nullptr;
lv_obj_t* uiHistoryRows[8] = {};
lv_obj_t* uiHistorySummary = nullptr;
lv_obj_t* uiSettingsSetpoint = nullptr;
lv_obj_t* uiSettingsKp = nullptr;
lv_obj_t* uiSettingsKi = nullptr;
lv_obj_t* uiSettingsState = nullptr;
lv_obj_t* uiSettingsPower = nullptr;
lv_obj_t* uiSettingsNotice = nullptr;
lv_obj_t* uiInfoSetupSsid = nullptr;
lv_obj_t* uiInfoSetupPassword = nullptr;
lv_obj_t* uiInfoToken = nullptr;
lv_obj_t* uiInfoPin = nullptr;
lv_obj_t* uiInfoMessage = nullptr;
static lv_color_t uiBuffer[SCR_W * 30];

UiPage uiPage = UiPage::HOME;

constexpr uint32_t C_BG = 0x101820;
constexpr uint32_t C_SURFACE = 0x202C38;
constexpr uint32_t C_ACC = 0x20B7A4;
constexpr uint32_t C_FG = 0xF1F5F9;
constexpr uint32_t C_MUTED = 0xAAB7C4;
constexpr uint32_t C_HEAT = 0xF0A43C;
constexpr uint32_t C_RED = 0xE34A55;
constexpr uint32_t C_GRN = 0x42B883;
constexpr uint32_t C_BTN = 0x354656;

void setUiNotice(const char* text) {
  portENTER_CRITICAL(&uiNoticeLock);
  snprintf(uiNotice, sizeof(uiNotice), "%s", text ? text : "");
  portEXIT_CRITICAL(&uiNoticeLock);
}

void copyUiNotice(char* destination, size_t capacity) {
  if (!capacity) {
    return;
  }
  portENTER_CRITICAL(&uiNoticeLock);
  snprintf(destination, capacity, "%s", uiNotice);
  portEXIT_CRITICAL(&uiNoticeLock);
}

const char* faultText(uint8_t value) {
  switch (static_cast<Fault>(value)) {
    case Fault::SENSOR:
      return "FAULT: sensor";
    case Fault::OVERTEMP:
      return "FAULT: over-temperature";
    case Fault::RUNAWAY:
      return "FAULT: heating failure";
    case Fault::SWITCH:
      return "FAULT: load switch sequence";
    case Fault::SYSTEM:
      return "FAULT: system";
    default:
      return "";
  }
}

void setUiLabel(lv_obj_t* label, const char* text) {
  if (label && strcmp(lv_label_get_text(label), text) != 0) {
    lv_label_set_text(label, text);
  }
}

lv_obj_t* makeUiLabel(lv_obj_t* parent, const char* text, int32_t x, int32_t y, int32_t width, int32_t height, const lv_font_t* font, uint32_t color, lv_text_align_t align = LV_TEXT_ALIGN_LEFT) {
  lv_obj_t* label = lv_label_create(parent);
  lv_label_set_text(label, text);
  lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
  lv_obj_set_pos(label, x, y);
  lv_obj_set_size(label, width, height);
  lv_obj_set_style_text_font(label, font, LV_PART_MAIN);
  lv_obj_set_style_text_color(label, lv_color_hex(color), LV_PART_MAIN);
  lv_obj_set_style_text_align(label, align, LV_PART_MAIN);
  return label;
}

lv_obj_t* makeUiButton(lv_obj_t* parent, const char* text, int32_t x, int32_t y, int32_t width, int32_t height, uint32_t color, lv_event_cb_t callback) {
  lv_obj_t* button = lv_button_create(parent);
  lv_obj_set_pos(button, x, y);
  lv_obj_set_size(button, width, height);
  lv_obj_set_style_bg_color(button, lv_color_hex(color), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(button, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_border_width(button, 0, LV_PART_MAIN);
  lv_obj_set_style_radius(button, 10, LV_PART_MAIN);
  lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, nullptr);
  lv_obj_t* label = lv_label_create(button);
  lv_label_set_text(label, text);
  lv_obj_set_style_text_font(label, &lv_font_montserrat_16, LV_PART_MAIN);
  lv_obj_set_style_text_color(label, lv_color_hex(C_FG), LV_PART_MAIN);
  lv_obj_center(label);
  return button;
}

lv_obj_t* makeUiPanel(lv_obj_t* parent) {
  lv_obj_t* panel = lv_obj_create(parent);
  lv_obj_set_pos(panel, 0, 44);
  lv_obj_set_size(panel, SCR_W, SCR_H - 44);
  lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_color(panel, lv_color_hex(C_BG), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_border_width(panel, 0, LV_PART_MAIN);
  return panel;
}

void lvglFlush(lv_display_t* display, const lv_area_t* area, uint8_t* pixels) {
  gfx->draw16bitRGBBitmap(area->x1, area->y1, reinterpret_cast<uint16_t*>(pixels), area->x2 - area->x1 + 1, area->y2 - area->y1 + 1);
  lv_display_flush_ready(display);
}

void lvglTouchRead(lv_indev_t*, lv_indev_data_t* data) {
  int16_t x = 0;
  int16_t y = 0;
  const TouchStatus status = touchRead(x, y);
  if (status == TouchStatus::ERROR) {
    data->state = LV_INDEV_STATE_RELEASED;
    return;
  }
  data->state = status == TouchStatus::PRESSED ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
  data->point.x = x;
  data->point.y = y;
}

bool enqueueUiCommand(UiCommand command) {
  if (uiCommandQueue && xQueueSend(uiCommandQueue, &command, 0) == pdTRUE) {
    return true;
  }
  setUiNotice("UI busy; action not queued");
  return false;
}

void showUiPage(UiPage page) {
  wifiInfoVisible = false;
  uiPage = page;
  if (uiHistoryPanel) {
    if (page == UiPage::HISTORY) {
      lv_obj_clear_flag(uiHistoryPanel, LV_OBJ_FLAG_HIDDEN);
    } else {
      lv_obj_add_flag(uiHistoryPanel, LV_OBJ_FLAG_HIDDEN);
    }
  }
  if (uiSettingsPanel) {
    if (page == UiPage::SETTINGS) {
      lv_obj_clear_flag(uiSettingsPanel, LV_OBJ_FLAG_HIDDEN);
    } else {
      lv_obj_add_flag(uiSettingsPanel, LV_OBJ_FLAG_HIDDEN);
    }
  }
  if (uiInfoPanel) {
    lv_obj_add_flag(uiInfoPanel, LV_OBJ_FLAG_HIDDEN);
  }
}

void uiHomeClicked(lv_event_t*) {
  showUiPage(UiPage::HOME);
}

void uiHistoryClicked(lv_event_t*) {
  showUiPage(UiPage::HISTORY);
}

void uiSettingsClicked(lv_event_t*) {
  showUiPage(UiPage::SETTINGS);
}

void uiWifiClicked(lv_event_t*) {
  wifiInfoVisible = !wifiInfoVisible;
  wifiInfoShownAt = millis();
  if (wifiInfoVisible) {
    lv_obj_add_flag(uiHistoryPanel, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(uiSettingsPanel, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(uiInfoPanel, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_add_flag(uiInfoPanel, LV_OBJ_FLAG_HIDDEN);
    setUiLabel(uiInfoSetupSsid, "");
    setUiLabel(uiInfoSetupPassword, "");
    setUiLabel(uiInfoToken, "");
    setUiLabel(uiInfoPin, "");
    if (uiPage == UiPage::HISTORY) {
      lv_obj_clear_flag(uiHistoryPanel, LV_OBJ_FLAG_HIDDEN);
    }
    if (uiPage == UiPage::SETTINGS) {
      lv_obj_clear_flag(uiSettingsPanel, LV_OBJ_FLAG_HIDDEN);
    }
  }
}

void uiCloseInfoClicked(lv_event_t*) {
  wifiInfoVisible = false;
  lv_obj_add_flag(uiInfoPanel, LV_OBJ_FLAG_HIDDEN);
  if (uiPage == UiPage::HISTORY) {
    lv_obj_clear_flag(uiHistoryPanel, LV_OBJ_FLAG_HIDDEN);
  }
  if (uiPage == UiPage::SETTINGS) {
    lv_obj_clear_flag(uiSettingsPanel, LV_OBJ_FLAG_HIDDEN);
  }
  setUiLabel(uiInfoSetupSsid, "");
  setUiLabel(uiInfoSetupPassword, "");
  setUiLabel(uiInfoToken, "");
  setUiLabel(uiInfoPin, "");
}

void uiPairClicked(lv_event_t*) {
  enqueueUiCommand(UiCommand::PAIR);
}

void uiMinusClicked(lv_event_t*) {
  enqueueUiCommand(UiCommand::SETPOINT_DOWN);
}

void uiPlusClicked(lv_event_t*) {
  enqueueUiCommand(UiCommand::SETPOINT_UP);
}

void uiKpMinusClicked(lv_event_t*) {
  enqueueUiCommand(UiCommand::KP_DOWN);
}

void uiKpPlusClicked(lv_event_t*) {
  enqueueUiCommand(UiCommand::KP_UP);
}

void uiKiMinusClicked(lv_event_t*) {
  enqueueUiCommand(UiCommand::KI_DOWN);
}

void uiKiPlusClicked(lv_event_t*) {
  enqueueUiCommand(UiCommand::KI_UP);
}

void uiRunClicked(lv_event_t*) {
  enqueueUiCommand(UiCommand::START_STOP_RESET);
}

bool beginUi() {
  lv_init();
  lv_tick_set_cb([]() -> uint32_t {
    return millis();
  });
  uiDisplay = lv_display_create(SCR_W, SCR_H);
  if (!uiDisplay) {
    return false;
  }
  lv_display_set_default(uiDisplay);
  lv_display_set_color_format(uiDisplay, LV_COLOR_FORMAT_RGB565);
  lv_display_set_flush_cb(uiDisplay, lvglFlush);
  lv_display_set_buffers(uiDisplay, uiBuffer, nullptr, sizeof(uiBuffer), LV_DISPLAY_RENDER_MODE_PARTIAL);
  lv_indev_t* input = lv_indev_create();
  if (!input) {
    uiDisplay = nullptr;
    return false;
  }
  lv_indev_set_type(input, LV_INDEV_TYPE_POINTER);
  lv_indev_set_display(input, uiDisplay);
  lv_indev_set_read_cb(input, lvglTouchRead);

  lv_obj_t* screen = lv_screen_active();
  lv_obj_clear_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_color(screen, lv_color_hex(C_BG), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, LV_PART_MAIN);

  lv_obj_t* header = lv_obj_create(screen);
  lv_obj_set_pos(header, 0, 0);
  lv_obj_set_size(header, SCR_W, 44);
  lv_obj_clear_flag(header, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_color(header, lv_color_hex(C_SURFACE), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(header, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_border_width(header, 0, LV_PART_MAIN);
  makeUiLabel(header, "CHAMBER", 8, 12, 88, 20, &lv_font_montserrat_14, C_FG);
  makeUiButton(header, "HOME", 98, 6, 54, 32, C_BTN, uiHomeClicked);
  makeUiButton(header, "HIST", 156, 6, 58, 32, C_BTN, uiHistoryClicked);
  makeUiButton(header, "SET", 218, 6, 52, 32, C_BTN, uiSettingsClicked);
  makeUiButton(header, "Wi-Fi", 274, 6, 68, 32, C_ACC, uiWifiClicked);
  makeUiButton(header, "PAIR", 346, 6, 74, 32, C_BTN, uiPairClicked);

  lv_obj_t* tempCard = lv_obj_create(screen);
  lv_obj_set_pos(tempCard, 12, 54);
  lv_obj_set_size(tempCard, 220, 132);
  lv_obj_clear_flag(tempCard, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_color(tempCard, lv_color_hex(C_SURFACE), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(tempCard, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_border_width(tempCard, 0, LV_PART_MAIN);
  lv_obj_set_style_radius(tempCard, 12, LV_PART_MAIN);
  makeUiLabel(tempCard, "TEMPERATURE", 12, 8, 190, 22, &lv_font_montserrat_14, C_MUTED);
  uiTemperature = makeUiLabel(tempCard, "--.- C", 10, 34, 200, 70, &lv_font_montserrat_40, C_FG);

  lv_obj_t* setCard = lv_obj_create(screen);
  lv_obj_set_pos(setCard, 248, 54);
  lv_obj_set_size(setCard, 220, 132);
  lv_obj_clear_flag(setCard, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_color(setCard, lv_color_hex(C_SURFACE), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(setCard, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_border_width(setCard, 0, LV_PART_MAIN);
  lv_obj_set_style_radius(setCard, 12, LV_PART_MAIN);
  makeUiLabel(setCard, "SET POINT", 12, 8, 190, 22, &lv_font_montserrat_14, C_MUTED);
  uiSetpoint = makeUiLabel(setCard, "45 C", 12, 34, 190, 48, &lv_font_montserrat_32, C_ACC);
  makeUiButton(setCard, "-", 12, 88, 84, 34, C_BTN, uiMinusClicked);
  makeUiButton(setCard, "+", 124, 88, 84, 34, C_BTN, uiPlusClicked);

  uiDuty = lv_bar_create(screen);
  lv_obj_set_pos(uiDuty, 12, 198);
  lv_obj_set_size(uiDuty, 456, 16);
  lv_bar_set_range(uiDuty, 0, 100);
  lv_obj_set_style_bg_color(uiDuty, lv_color_hex(C_SURFACE), LV_PART_MAIN);
  lv_obj_set_style_bg_color(uiDuty, lv_color_hex(C_HEAT), LV_PART_INDICATOR);
  lv_obj_set_style_radius(uiDuty, 8, LV_PART_MAIN);
  lv_obj_set_style_radius(uiDuty, 8, LV_PART_INDICATOR);
  uiState = makeUiLabel(screen, "IDLE", 12, 219, 300, 28, &lv_font_montserrat_20, C_MUTED);
  uiPairStatus = makeUiLabel(screen, "", 12, 250, 300, 24, &lv_font_montserrat_14, C_ACC);
  uiPower = makeUiLabel(screen, "", 12, 274, 300, 32, &lv_font_montserrat_14, C_RED);
  uiSdStatus = makeUiLabel(screen, "", 12, 302, 180, 16, &lv_font_montserrat_14, C_MUTED);
  uiRunButton = lv_button_create(screen);
  lv_obj_set_pos(uiRunButton, 330, 258);
  lv_obj_set_size(uiRunButton, 138, 50);
  lv_obj_set_style_bg_color(uiRunButton, lv_color_hex(C_GRN), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(uiRunButton, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_border_width(uiRunButton, 0, LV_PART_MAIN);
  lv_obj_set_style_radius(uiRunButton, 12, LV_PART_MAIN);
  lv_obj_add_event_cb(uiRunButton, uiRunClicked, LV_EVENT_CLICKED, nullptr);
  uiRunLabel = lv_label_create(uiRunButton);
  lv_label_set_text(uiRunLabel, "START");
  lv_obj_set_style_text_font(uiRunLabel, &lv_font_montserrat_20, LV_PART_MAIN);
  lv_obj_center(uiRunLabel);

  uiHistoryPanel = makeUiPanel(screen);
  makeUiLabel(uiHistoryPanel, "RECENT HISTORY", 12, 8, 456, 22, &lv_font_montserrat_16, C_FG);
  uiHistorySummary = makeUiLabel(uiHistoryPanel, "Since boot; one sample every 10s; 12-sample ring", 12, 31, 456, 20, &lv_font_montserrat_14, C_MUTED);
  for (uint8_t i = 0; i < 8; ++i) {
    uiHistoryRows[i] = makeUiLabel(uiHistoryPanel, "", 12, 54 + i * 25, 456, 21, &lv_font_montserrat_14, C_FG);
  }
  lv_obj_add_flag(uiHistoryPanel, LV_OBJ_FLAG_HIDDEN);

  uiSettingsPanel = makeUiPanel(screen);
  makeUiLabel(uiSettingsPanel, "CONTROL SETTINGS", 12, 8, 456, 22, &lv_font_montserrat_16, C_FG);
  uiSettingsSetpoint = makeUiLabel(uiSettingsPanel, "Setpoint --.- C", 12, 39, 230, 22, &lv_font_montserrat_14, C_FG);
  makeUiButton(uiSettingsPanel, "-", 302, 34, 62, 32, C_BTN, uiMinusClicked);
  makeUiButton(uiSettingsPanel, "+", 376, 34, 62, 32, C_BTN, uiPlusClicked);
  uiSettingsKp = makeUiLabel(uiSettingsPanel, "Kp --.-", 12, 88, 230, 22, &lv_font_montserrat_14, C_FG);
  makeUiButton(uiSettingsPanel, "-", 302, 82, 62, 32, C_BTN, uiKpMinusClicked);
  makeUiButton(uiSettingsPanel, "+", 376, 82, 62, 32, C_BTN, uiKpPlusClicked);
  uiSettingsKi = makeUiLabel(uiSettingsPanel, "Ki --", 12, 137, 230, 22, &lv_font_montserrat_14, C_FG);
  makeUiButton(uiSettingsPanel, "-", 302, 131, 62, 32, C_BTN, uiKiMinusClicked);
  makeUiButton(uiSettingsPanel, "+", 376, 131, 62, 32, C_BTN, uiKiPlusClicked);
  uiSettingsState = makeUiLabel(uiSettingsPanel, "", 12, 181, 456, 20, &lv_font_montserrat_14, C_MUTED);
  uiSettingsPower = makeUiLabel(uiSettingsPanel, "", 12, 202, 456, 20, &lv_font_montserrat_14, C_MUTED);
  uiSettingsNotice = makeUiLabel(uiSettingsPanel, "", 12, 227, 456, 28, &lv_font_montserrat_14, C_ACC);
  lv_obj_add_flag(uiSettingsPanel, LV_OBJ_FLAG_HIDDEN);

  uiInfoPanel = makeUiPanel(screen);
  makeUiLabel(uiInfoPanel, "WI-FI SETUP / HTTPS CREDENTIALS", 12, 8, 456, 24, &lv_font_montserrat_16, C_FG);
  makeUiLabel(uiInfoPanel, "Setup network", 12, 42, 180, 22, &lv_font_montserrat_14, C_ACC);
  uiInfoSetupSsid = makeUiLabel(uiInfoPanel, "", 12, 64, 456, 22, &lv_font_montserrat_16, C_FG);
  makeUiLabel(uiInfoPanel, "Password (shown only on this screen)", 12, 88, 456, 22, &lv_font_montserrat_14, C_ACC);
  uiInfoSetupPassword = makeUiLabel(uiInfoPanel, "", 12, 110, 456, 22, &lv_font_montserrat_16, C_FG);
  uiInfoToken = makeUiLabel(uiInfoPanel, "", 12, 138, 456, 36, &lv_font_montserrat_14, C_FG);
  uiInfoPin = makeUiLabel(uiInfoPanel, "", 12, 178, 456, 36, &lv_font_montserrat_14, C_FG);
  uiInfoMessage = makeUiLabel(uiInfoPanel, "Connect, then open http://192.168.4.1", 12, 220, 330, 30, &lv_font_montserrat_14, C_MUTED);
  makeUiButton(uiInfoPanel, "CLOSE", 360, 220, 108, 36, C_BTN, uiCloseInfoClicked);
  lv_obj_add_flag(uiInfoPanel, LV_OBJ_FLAG_HIDDEN);
  return true;
}

void updateUi(const ControllerSnapshot& snapshot, const ControllerHistorySnapshot& history) {
  if (!uiDisplay) {
    return;
  }
  char text[128];
  char notice[sizeof(uiNotice)] = {};
  copyUiNotice(notice, sizeof(notice));
  if (wifiInfoVisible && millis() - wifiInfoShownAt >= 30000) {
    wifiInfoVisible = false;
    lv_obj_add_flag(uiInfoPanel, LV_OBJ_FLAG_HIDDEN);
    if (uiPage == UiPage::HISTORY) {
      lv_obj_clear_flag(uiHistoryPanel, LV_OBJ_FLAG_HIDDEN);
    }
    if (uiPage == UiPage::SETTINGS) {
      lv_obj_clear_flag(uiSettingsPanel, LV_OBJ_FLAG_HIDDEN);
    }
    setUiLabel(uiInfoSetupSsid, "");
    setUiLabel(uiInfoSetupPassword, "");
    setUiLabel(uiInfoToken, "");
    setUiLabel(uiInfoPin, "");
  }
  if (!isfinite(snapshot.temperature)) {
    strcpy(text, "--.- C");
  } else {
    snprintf(text, sizeof(text), "%.1f C", snapshot.temperature);
  }
  setUiLabel(uiTemperature, text);
  snprintf(text, sizeof(text), "%.0f C", snapshot.setpoint);
  setUiLabel(uiSetpoint, text);
  lv_bar_set_value(uiDuty, constrain((int)(snapshot.output * 100.0f + 0.5f), 0, 100), LV_ANIM_OFF);
  if (snapshot.fault != static_cast<uint8_t>(Fault::NONE)) {
    setUiLabel(uiState, faultText(snapshot.fault));
    lv_obj_set_style_text_color(uiState, lv_color_hex(C_RED), LV_PART_MAIN);
  } else if (snapshot.enabled) {
    const char* load = snapshot.state == static_cast<uint8_t>(Sw::ON) ? "(relay)" : snapshot.state == static_cast<uint8_t>(Sw::OFF) ? "" : "(triac)";
    snprintf(text, sizeof(text), "HEATING %d%% %s", (int)(snapshot.output * 100.0f + 0.5f), load);
    setUiLabel(uiState, text);
    lv_obj_set_style_text_color(uiState, lv_color_hex(C_HEAT), LV_PART_MAIN);
  } else {
    setUiLabel(uiState, "IDLE");
    lv_obj_set_style_text_color(uiState, lv_color_hex(C_MUTED), LV_PART_MAIN);
  }
  setUiLabel(uiPower, snapshot.usbOnlyPower ? "USB POWER ONLY - HEATING DISABLED" : "");
  setUiLabel(uiSdStatus, snapshot.sdReady ? "SD READY" : "NO SD");
  if (snapshot.showPasskey) {
    snprintf(text, sizeof(text), "PAIR PASSKEY: %06lu", (unsigned long)snapshot.passkey);
  } else {
    snprintf(text, sizeof(text), "%s", snapshot.pairingOpen ? "BLE PAIRING OPEN" : notice);
  }
  setUiLabel(uiPairStatus, text);
  setUiLabel(uiRunLabel, snapshot.fault != static_cast<uint8_t>(Fault::NONE) ? "RESET" : snapshot.enabled ? "STOP" : "START");
  lv_obj_set_style_bg_color(uiRunButton, lv_color_hex(snapshot.fault != static_cast<uint8_t>(Fault::NONE) ? C_RED : snapshot.enabled ? C_HEAT : C_GRN), LV_PART_MAIN);

  snprintf(text, sizeof(text), "Setpoint %.1f C", snapshot.setpoint);
  setUiLabel(uiSettingsSetpoint, text);
  snprintf(text, sizeof(text), "Proportional gain Kp %.2f", snapshot.kp);
  setUiLabel(uiSettingsKp, text);
  snprintf(text, sizeof(text), "Integral gain Ki %.3f", snapshot.ki);
  setUiLabel(uiSettingsKi, text);
  setUiLabel(uiSettingsState, snapshot.settingsDirty ? "Changes save automatically while heating is stopped." : "PID gain edits are available only while stopped and load-off.");
  snprintf(text, sizeof(text), "Power: %s | Sensor: %s | UTC: %s", snapshot.usbOnlyPower ? "USB only" : "PSU", snapshot.sensorReady ? "ready" : "not ready", snapshot.utc[0] ? "valid" : "not synced");
  setUiLabel(uiSettingsPower, text);
  setUiLabel(uiSettingsNotice, notice);

  const uint8_t shown = history.count > 8 ? 8 : history.count;
  const uint8_t first = history.count - shown;
  for (uint8_t i = 0; i < 8; ++i) {
    if (i >= shown) {
      setUiLabel(uiHistoryRows[i], "");
      continue;
    }
    const ControllerHistoryPoint& point = history.points[first + i];
    if (point.temperatureTenthsC == INT16_MIN) {
      snprintf(text, sizeof(text), "U+%lus   --.- / %.1f C   %u%%", (unsigned long)point.uptimeSeconds, point.setpointTenthsC / 10.0f, point.outputPercent);
    } else {
      snprintf(text, sizeof(text), "U+%lus   %.1f / %.1f C   %u%%", (unsigned long)point.uptimeSeconds, point.temperatureTenthsC / 10.0f, point.setpointTenthsC / 10.0f, point.outputPercent);
    }
    setUiLabel(uiHistoryRows[i], text);
  }
  snprintf(text, sizeof(text), "%u samples; oldest to newest (10s sampling)", history.count);
  setUiLabel(uiHistorySummary, text);

  if (wifiInfoVisible) {
    char ssid[17] = {};
    char password[33] = {};
    char token[BearerAuth::kTokenSize + 1] = {};
    char pin[45] = {};
    if (wifiService.copyOnboardingCredentials(ssid, password)) {
      setUiLabel(uiInfoSetupSsid, ssid);
      setUiLabel(uiInfoSetupPassword, password);
      setUiLabel(uiInfoToken, "");
      setUiLabel(uiInfoPin, "");
      setUiLabel(uiInfoMessage, "Connect to setup Wi-Fi, then open http://192.168.4.1");
    } else if (wifiService.copyScreenCredentials(token, pin)) {
      setUiLabel(uiInfoSetupSsid, "");
      setUiLabel(uiInfoSetupPassword, "");
      snprintf(text, sizeof(text), "Bearer token (local screen only): %s", token);
      setUiLabel(uiInfoToken, text);
      snprintf(text, sizeof(text), "TLS public-key pin (sha256//): %s", pin);
      setUiLabel(uiInfoPin, text);
      setUiLabel(uiInfoMessage, "Use these values before this view closes.");
    } else {
      setUiLabel(uiInfoSetupSsid, "");
      setUiLabel(uiInfoSetupPassword, "");
      setUiLabel(uiInfoToken, "");
      setUiLabel(uiInfoPin, "");
      setUiLabel(uiInfoMessage, "Use local Wi-Fi setup or USB provisioning.");
    }
    mbedtls_platform_zeroize(ssid, sizeof(ssid));
    mbedtls_platform_zeroize(password, sizeof(password));
    mbedtls_platform_zeroize(token, sizeof(token));
    mbedtls_platform_zeroize(pin, sizeof(pin));
  }
}

void uiTask(void*) {
  uint32_t lastRefresh = 0;
  for (;;) {
    const uint32_t now = millis();
    if (uiDisplay && now - lastRefresh >= UI_MS) {
      lastRefresh = now;
      const ControllerSnapshot snapshot = controllerSnapshot.read();
      ControllerHistorySnapshot history = {};
      if (historyMutex && xSemaphoreTake(historyMutex, pdMS_TO_TICKS(5)) == pdTRUE) {
        history = controllerHistory.snapshot();
        xSemaphoreGive(historyMutex);
      }
      updateUi(snapshot, history);
    }
    if (uiDisplay) {
      lv_timer_handler();
    }
    vTaskDelay(pdMS_TO_TICKS(5));
  }
}

// Called only by loop(), including for commands received from other transports.
// Keeping one dispatch path ensures USB, HTTPS, BLE and touch actions receive
// the same setpoint, state and fault guards.
void executeControllerCommand(const char* line, char* reply, size_t capacity) {
  if (!strcmp(line, "HELP")) {
    snprintf(reply, capacity, "OK HELP STATUS GET SET SET <C> START STOP RESET; USB_ONLY dims display, blocks heating, keeps Wi-Fi off and BLE non-advertising");
  } else if (!strcmp(line, "STATUS")) {
    char utc[21];
    timeService.utc(utc);
    snprintf(reply, capacity, "OK tempC=%.2f set=%.1f duty=%.3f load=%u enabled=%u fault=%u sensor=%u power=%s utc=%s ms=%llu", tempC, setpoint, duty, (unsigned)swState, (unsigned)enabled, (unsigned)fault, (unsigned)sensorReady(millis()), usbOnlyPower ? "USB_ONLY" : "PSU", utc,
             static_cast<unsigned long long>(esp_timer_get_time() / 1000));
  } else if (!strcmp(line, "GET SET")) {
    snprintf(reply, capacity, "OK SET %.1f", setpoint);
  } else if (!strncmp(line, "SET ", 4)) {
    char* end = nullptr;
    const float value = strtof(line + 4, &end);
    if (end == line + 4 || *end != '\0' || !setSetpoint(value)) {
      snprintf(reply, capacity, "ERR SET");
    } else {
      snprintf(reply, capacity, "OK SET; persistence pending until idle");
    }
  } else if (!strcmp(line, "START")) {
    snprintf(reply, capacity, requestStart() ? "OK START" : "ERR START");
  } else if (!strcmp(line, "STOP")) {
    requestStop();
    snprintf(reply, capacity, "OK STOP");
  } else if (!strcmp(line, "RESET")) {
    snprintf(reply, capacity, requestReset() ? "OK RESET" : "ERR RESET");
  } else {
    snprintf(reply, capacity, "ERR COMMAND");
  }
}

void pollUiCommands() {
  if (!uiCommandQueue) {
    return;
  }
  UiCommand command;
  for (uint8_t i = 0; i < 8 && xQueueReceive(uiCommandQueue, &command, 0) == pdTRUE; ++i) {
    char message[48];
    switch (command) {
      case UiCommand::SETPOINT_DOWN:
        snprintf(message, sizeof(message), "%s", setSetpoint(max(SET_MIN, setpoint - 1.0f)) ? "Setpoint updated" : "Setpoint rejected");
        break;
      case UiCommand::SETPOINT_UP:
        snprintf(message, sizeof(message), "%s", setSetpoint(min(SET_MAX, setpoint + 1.0f)) ? "Setpoint updated" : "Setpoint rejected");
        break;
      case UiCommand::START_STOP_RESET:
        if (fault != Fault::NONE) {
          snprintf(message, sizeof(message), "%s", requestReset() ? "Reset accepted" : "Reset rejected");
        } else if (enabled) {
          requestStop();
          snprintf(message, sizeof(message), "Stopped");
        } else {
          snprintf(message, sizeof(message), "%s", requestStart() ? "Start accepted" : "Start rejected");
        }
        break;
      case UiCommand::PAIR:
        snprintf(message, sizeof(message), "%s", bleService.openPairing(millis()) ? "BLE pairing window opened" : "BLE not ready");
        break;
      case UiCommand::KP_DOWN:
        snprintf(message, sizeof(message), "%s", adjustPidGain(true, -0.5f) ? "Kp updated" : "Kp edit unavailable or at limit");
        break;
      case UiCommand::KP_UP:
        snprintf(message, sizeof(message), "%s", adjustPidGain(true, 0.5f) ? "Kp updated" : "Kp edit unavailable or at limit");
        break;
      case UiCommand::KI_DOWN:
        snprintf(message, sizeof(message), "%s", adjustPidGain(false, -0.005f) ? "Ki updated" : "Ki edit unavailable or at limit");
        break;
      case UiCommand::KI_UP:
        snprintf(message, sizeof(message), "%s", adjustPidGain(false, 0.005f) ? "Ki updated" : "Ki edit unavailable or at limit");
        break;
    }
    setUiNotice(message);
  }
}

bool handleUsbProvision(char* line) {
  if (!strcmp(line, "ERASE WIFI")) {
    Serial.println(wifiService.erase() ? "OK PENDING" : "ERR BUSY");
    return true;
  }
  if (strncmp(line, "PROVISION ", 10)) {
    return false;
  }
  char* name = line + 10;
  char* separator = strchr(name, ' ');
  if (!separator) {
    Serial.println("ERR PROVISION");
    return true;
  }
  *separator++ = '\0';
  char* end = nullptr;
  const unsigned long length = strtoul(separator, &end, 10);
  if (end == separator || *end || length > ProvisionFrame::kCapacity) {
    Serial.println("ERR PROVISION");
    return true;
  }
  ProvisionFrame::Kind kind;
  if (!strcmp(name, "SSID")) {
    kind = ProvisionFrame::Kind::SSID;
  } else if (!strcmp(name, "PASSWORD")) {
    kind = ProvisionFrame::Kind::PASSWORD;
  } else {
    Serial.println("ERR PROVISION");
    return true;
  }
  if (wifiService.busy()) {
    Serial.println("ERR BUSY");
    return true;
  }
  if (!provisionHex.begin(kind, length, millis())) {
    Serial.println("ERR PROVISION");
    return true;
  }
  provisioningInput = true;
  Serial.println("READY HEX");
  return true;
}

bool wifiManagerStarted = false;
bool bleManagerStarted = false;
bool timeWorkerStarted = false;
uint32_t lastPowerServiceAttempt = 0;

void startPoweredServices(uint32_t now) {
  wifiService.setPowerAllowed(!usbOnlyPower);
  if (!wifiManagerStarted) {
    wifiManagerStarted = wifiService.begin();
    if (!wifiManagerStarted) {
      Serial.println("ERROR: Wi-Fi manager creation failed");
    }
  }
  if (usbOnlyPower || now - lastPowerServiceAttempt < 5000) {
    return;
  }
  lastPowerServiceAttempt = now;
  if (!bleManagerStarted) {
    bleService.setPowerAllowed(true);
    bleManagerStarted = bleService.begin();
    if (!bleManagerStarted) {
      Serial.println("ERROR: BLE manager creation failed");
    }
  }
  if (!timeWorkerStarted) {
    timeWorkerStarted = timeService.begin();
    if (!timeWorkerStarted) {
      Serial.println("ERROR: time worker creation failed");
    }
  }
}

void executeUsbCommand(char* line) {
  if (!strcmp(line, "ERASE BLE")) {
    Serial.println(bleService.eraseBonds() ? "OK PENDING" : "ERR BUSY");
    return;
  }
  if (handleUsbProvision(line)) {
    return;
  }
  char reply[160];
  executeControllerCommand(line, reply, sizeof(reply));
  Serial.println(reply);
}

void pollRemoteCommands(uint32_t now) {
  RemoteBridge::Request request;
  if (!remoteBridge.claim(now, request)) {
    return;
  }
  char reply[RemoteBridge::kReplySize];
  executeControllerCommand(request.command, reply, sizeof(reply));
  remoteBridge.complete(request, reply);
}

void publishControllerSnapshot() {
  ControllerSnapshot snapshot = {};
  snapshot.temperature = tempC;
  snapshot.setpoint = setpoint;
  snapshot.output = duty;
  snapshot.uptimeMs = static_cast<uint64_t>(esp_timer_get_time() / 1000);
  snapshot.load = static_cast<uint8_t>(loadIsOn);
  snapshot.enabled = static_cast<uint8_t>(enabled);
  snapshot.fault = static_cast<uint8_t>(fault);
  snapshot.state = static_cast<uint8_t>(swState);
  snapshot.sensorReady = static_cast<uint8_t>(sensorReady(millis()));
  snapshot.usbOnlyPower = static_cast<uint8_t>(usbOnlyPower);
  snapshot.sdReady = static_cast<uint8_t>(sdLogger.ready());
  snapshot.settingsDirty = static_cast<uint8_t>(settingsDirty);
  snapshot.kp = pid.kp;
  snapshot.ki = pid.ki;
  bool showPasskey = false;
  snapshot.pairingOpen = static_cast<uint8_t>(bleService.pairingDisplay(millis(), snapshot.passkey, showPasskey));
  snapshot.showPasskey = static_cast<uint8_t>(showPasskey);
  timeService.utc(snapshot.utc);
  controllerSnapshot.publish(snapshot);
}

void pollUsbCommands() {
  static char line[96];
  static size_t length = 0;
  static bool discard = false;
  static bool carriageReturn = false;
  static bool haveCommand = false;
  static uint32_t lastCommand = 0;
  bool eraseSuccess = false;
  if (bleService.takeEraseResult(eraseSuccess)) {
    Serial.println(eraseSuccess ? "OK ERASE BLE" : "ERR ERASE BLE");
  }
  bool provisionSuccess = false;
  if (wifiService.takeResult(provisionSuccess)) {
    Serial.println(provisionSuccess ? "OK PROVISION" : "ERR PROVISION");
  }
  if (provisioningInput && provisionHex.expire(millis())) {
    provisioningInput = false;
    Serial.println("ERR PROVISION TIMEOUT");
  }
  for (unsigned count = 0; count < 32 && Serial.available() > 0; ++count) {
    const int c = Serial.read();
    if (c < 0) {
      break;
    }
    if (provisioningInput) {
      const auto result = provisionHex.append(static_cast<uint8_t>(c), millis());
      if (result == ProvisionHex::Result::COMPLETE) {
        provisioningInput = false;
        if (wifiService.save(provisionHex.frame())) {
          Serial.println("OK PENDING");
        } else {
          provisionHex.clear();
          Serial.println("ERR BUSY");
        }
      } else if (result == ProvisionHex::Result::INVALID || result == ProvisionHex::Result::TIMED_OUT) {
        provisioningInput = false;
        discard = c != '\n';
        Serial.println("ERR PROVISION");
      }
      continue;
    }
    if (c == '\r') {
      if (carriageReturn) {
        discard = true;
      }
      carriageReturn = true;
      continue;
    }
    if (c == '\n') {
      if (discard) {
        Serial.println("ERR LINE");
      } else if (length) {
        line[length] = '\0';
        const uint32_t now = millis();
        if (strcmp(line, "STOP") && haveCommand && now - lastCommand < 250) {
          Serial.println("ERR RATE");
        } else {
          lastCommand = now;
          haveCommand = true;
          executeUsbCommand(line);
        }
      }
      length = 0;
      discard = false;
      carriageReturn = false;
    } else if (carriageReturn || c < 32 || c > 126 || length >= sizeof(line) - 1) {
      discard = true;
    } else if (!discard) {
      line[length++] = (char)c;
    }
  }
}

// ================================================================ setup / loop
bool setupWatchdog() {
  esp_task_wdt_config_t cfg = {.timeout_ms = WDT_TIMEOUT_S * 1000, .idle_core_mask = 0, .trigger_panic = true};
  esp_err_t err = esp_task_wdt_reconfigure(&cfg);
  if (err == ESP_ERR_INVALID_STATE) {
    err = esp_task_wdt_init(&cfg);
  }
  if (err != ESP_OK) {
    failSystem("watchdog configuration", err);
    return false;
  }
  err = esp_task_wdt_add(NULL);
  if (err != ESP_OK) {
    failSystem("loop watchdog registration", err);
    return false;
  }
  loopWdtRegistered = true;
  return true;
}

void setup() {
  // Outputs first: relay and heartbeat low (R8 and the charge pump also hold them off in reset).
  pinMode(PIN_RELAY, OUTPUT);
  digitalWrite(PIN_RELAY, LOW);
  pinMode(PIN_HB, OUTPUT);
  digitalWrite(PIN_HB, LOW);
  pinMode(RTD_CS, OUTPUT);
  digitalWrite(RTD_CS, HIGH);
  pinMode(USB_POWER_STATUS_PIN, INPUT_PULLUP);
  pinMode(PSU_PRESENCE_PIN, INPUT_PULLDOWN);
  usbOnlyPower = PowerSourceGate::usbOnly(digitalRead(PSU_PRESENCE_PIN) == HIGH, digitalRead(USB_POWER_STATUS_PIN) == LOW);
  Serial.begin(115200);
#if ARDUINO_USB_CDC_ON_BOOT && ARDUINO_USB_MODE
  Serial.setTxTimeoutMs(0);
#endif
  RadioPlacement::report();
  loadSettings();

  rtdSpi.begin(RTD_SCK, RTD_MISO, RTD_MOSI, RTD_CS);

  i2cBusMutex = xSemaphoreCreateMutex();
  if (!i2cBusMutex) {
    Serial.println("ERROR: I2C mutex creation failed; I2C clients disabled");
  }
  historyMutex = xSemaphoreCreateMutex();
  if (!historyMutex) {
    Serial.println("WARN: history mutex creation failed; history screen empty");
  }
  Wire.begin(I2C_SDA, I2C_SCL, 400000);
  PmicBus pmic{i2cBusMutex};
  const auto pmicResult = BatteryFreePmic::configure(pmic);
  if (pmicResult != BatteryFreePmic::Result::OK) {
    Serial.printf("WARN: battery-free PMIC configuration failed (%u)\n", static_cast<unsigned>(pmicResult));
  }
  if (!lcdHardReset()) {
    Serial.println("WARN: TCA9554 not found at 0x20 (LCD reset)");
  }
  pinMode(LCD_BL, OUTPUT);
  analogWrite(LCD_BL, usbOnlyPower ? 48 : 255);
  const bool displayReady = gfx->begin();
  if (!displayReady) {
    Serial.println("WARN: display init failed");
  }
  touchBegin();
  if (!tpPresent) {
    Serial.println("WARN: FT6336 touch not found at 0x38");
  }
  if (!alarmAudio.begin(i2cBusMutex)) {
    Serial.println("WARN: ES8311 alarm audio unavailable");
  }
  sdBegin();

  if (!displayReady) {
    Serial.println("ERROR: LVGL UI unavailable");
  } else {
    uiCommandQueue = xQueueCreate(8, sizeof(UiCommand));
    if (!uiCommandQueue) {
      Serial.println("ERROR: UI command queue creation failed");
    } else if (!beginUi()) {
      Serial.println("ERROR: LVGL UI initialization failed");
      vQueueDelete(uiCommandQueue);
      uiCommandQueue = nullptr;
    }
  }
  if (!setupWatchdog()) {
    return;
  }
  markLoopAlive(millis());
  esp_timer_create_args_t timerArgs = {};
  timerArgs.callback = heartbeatCallback;
  timerArgs.dispatch_method = ESP_TIMER_TASK;
  timerArgs.name = "heartbeat";
  timerArgs.skip_unhandled_events = true;
  esp_err_t timerError = esp_timer_create(&timerArgs, &heartbeatTimer);
  if (timerError != ESP_OK) {
    failSystem("heartbeat timer create", timerError);
    return;
  }
  timerError = esp_timer_start_periodic(heartbeatTimer, HB_HALF_US);
  if (timerError != ESP_OK) {
    failSystem("heartbeat timer start", timerError);
    return;
  }
  portENTER_CRITICAL(&outputLock);
  heartbeatTimerRunning = true;
  portEXIT_CRITICAL(&outputLock);
  if (xTaskCreatePinnedToCore(ioTask, "io", 4096, nullptr, 3, nullptr, 0) != pdPASS) {
    failSystem("I/O task creation", ESP_ERR_NO_MEM);
    return;
  }
  publishControllerSnapshot();
  if (uiDisplay && xTaskCreatePinnedToCore(uiTask, "lvgl-ui", 6144, nullptr, 1, nullptr, 1) != pdPASS) {
    Serial.println("ERROR: LVGL worker creation failed; display controls unavailable");
    uiDisplay = nullptr;
  }
  startPoweredServices(millis());
  windowStart = millis();
  Serial.println("ms,utc,tempC,set,duty,load,fault");
}

void loop() {
  const uint32_t now = millis();
  const bool usbOnlyNow = PowerSourceGate::usbOnly(digitalRead(PSU_PRESENCE_PIN) == HIGH, digitalRead(USB_POWER_STATUS_PIN) == LOW);
  if (usbOnlyNow != usbOnlyPower) {
    usbOnlyPower = usbOnlyNow;
    analogWrite(LCD_BL, usbOnlyPower ? 48 : 255);
    wifiService.setPowerAllowed(!usbOnlyPower);
    if (bleManagerStarted) {
      bleService.setPowerAllowed(!usbOnlyPower);
    }
    // The USB path is only a prototype power source: fail to a low-load mode
    // and make heater shutdown independent of any browser/serial command.
    if (usbOnlyPower) {
      requestStop();
      loadForceOff();
      Serial.println("WARN: USB power only; heating disabled");
    } else {
      Serial.println("INFO: PSU power selected");
    }
  }
  startPoweredServices(now);
  if (loopWdtRegistered) {
    const esp_err_t err = esp_task_wdt_reset();
    if (err != ESP_OK) {
      loopWdtRegistered = false;
      failSystem("loop watchdog reset", err);
    }
  }
  markLoopAlive(now);
  portENTER_CRITICAL(&outputLock);
  const bool reportHealthTimeout = healthTimeoutPending;
  healthTimeoutPending = false;
  portEXIT_CRITICAL(&outputLock);
  if (reportHealthTimeout) {
    Serial.println("ERROR: heartbeat health timeout; heating disabled");
  }
  if (systemFailure) {
    fault = Fault::SYSTEM;
  }

  static uint32_t lastSampleMs = 0;
  portENTER_CRITICAL(&sensorLock);
  const bool haveSample = rtdPending;
  const float sampleOhm = rtdOhm;
  const bool sampleFaultBit = rtdFaultBit;
  const uint8_t sampleFaultReg = rtdFaultReg;
  rtdPending = false;
  portEXIT_CRITICAL(&sensorLock);
  if (haveSample) {
    takeSample(sampleOhm, sampleFaultBit, sampleFaultReg);
    const float dt = lastSampleMs ? (now - lastSampleMs) / 1000.0f : SAMPLE_MS / 1000.0f;
    lastSampleMs = now;
    if (enabled && fault == Fault::NONE && !isnan(tempC)) {
      duty = pidStep(tempC, dt);
    } else {
      duty = 0.0f;
    }
    checkRunaway(now);
    char utc[21];
    timeService.utc(utc);
    Serial.printf("%llu,%s,%.2f,%.1f,%.3f,%d,%d\n", static_cast<unsigned long long>(esp_timer_get_time() / 1000), utc, tempC, setpoint, duty, (int)loadIsOn, (int)fault);
  }
  if (lastSampleMs && now - lastSampleMs > 5000 && fault == Fault::NONE) {
    fault = Fault::SENSOR; // readings stopped
  }
  if (!lastSampleMs && now > 5000 && fault == Fault::NONE) {
    fault = Fault::SENSOR; // never started
  }

  if (fault != Fault::NONE) {
    loadForceOff();
    enabled = false;
    duty = 0.0f;
  } else {
    loadUpdate(enabled && windowOutput(now));
  }

  persistSettingsIfSafe(now);
  pollUiCommands();
  pollUsbCommands();
  pollRemoteCommands(millis());
  static bool audioAlarmState = false;
  static bool audioUsbOnlyState = true;
  if (audioAlarmState != (fault != Fault::NONE) || audioUsbOnlyState != usbOnlyPower) {
    audioAlarmState = fault != Fault::NONE;
    audioUsbOnlyState = usbOnlyPower;
    alarmAudio.setState(audioAlarmState, audioUsbOnlyState);
  }
  static uint32_t lastHistory = 0;
  if (now - lastHistory >= HISTORY_MS) {
    lastHistory = now;
    if (historyMutex && xSemaphoreTake(historyMutex, pdMS_TO_TICKS(5)) == pdTRUE) {
      controllerHistory.add(tempC, setpoint, duty, static_cast<uint8_t>(fault), static_cast<uint32_t>(esp_timer_get_time() / 1000000));
      xSemaphoreGive(historyMutex);
    }
  }
  if (now - lastLog >= LOG_MS) {
    lastLog = now;
    sdLog(static_cast<uint64_t>(esp_timer_get_time() / 1000));
  }
  publishControllerSnapshot();
}
