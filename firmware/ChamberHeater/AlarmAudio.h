#pragma once

#include <Arduino.h>
#include <ESP_I2S.h>
#include <Wire.h>
#include "I2cMutexGuard.h"

#include "AlarmTone.h"

// Codec setup and I2S writes run on a low-priority worker so audio work cannot
// block the controller loop; USB-only operation also reduces sample amplitude
// because the available input-power margin is an unmeasured prototype assumption.
class AlarmAudio {
public:
  bool begin(SemaphoreHandle_t i2cMutex) {
    if (!initializeCodec(i2cMutex)) {
      return false;
    }
    i2s_.setPins(13, 15, 16, -1, 12);
    if (!i2s_.begin(I2S_MODE_STD, AlarmTone::kSampleRate, I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO, I2S_STD_SLOT_BOTH)) {
      return false;
    }
    if (xTaskCreatePinnedToCore(taskEntry, "alarm-audio", 4096, this, 1, &task_, 1) != pdPASS) {
      i2s_.end();
      task_ = nullptr;
      return false;
    }
    return true;
  }

  void setState(bool alarm, bool usbOnly) {
    portENTER_CRITICAL(&stateLock_);
    alarm_ = alarm;
    usbOnly_ = usbOnly;
    TaskHandle_t task = task_;
    portEXIT_CRITICAL(&stateLock_);
    if (task) {
      xTaskNotifyGive(task);
    }
  }

private:
  static constexpr uint8_t kCodecAddress = 0x18;
  static constexpr uint8_t kCodecVolume20Percent = 0x32;
  static constexpr size_t kFramesPerChunk = 480;

  I2SClass i2s_;
  TaskHandle_t task_ = nullptr;
  portMUX_TYPE stateLock_ = portMUX_INITIALIZER_UNLOCKED;
  bool alarm_ = false;
  bool usbOnly_ = true;

  static bool writeRegister(SemaphoreHandle_t i2cMutex, uint8_t reg, uint8_t value) {
    I2cMutexGuard guard(i2cMutex, pdMS_TO_TICKS(20));
    if (!guard.locked()) {
      return false;
    }
    Wire.beginTransmission(kCodecAddress);
    if (Wire.write(reg) != 1 || Wire.write(value) != 1) {
      return false;
    }
    return Wire.endTransmission() == 0;
  }

  static bool initializeCodec(SemaphoreHandle_t i2cMutex) {
    if (!writeRegister(i2cMutex, 0x00, 0x1f)) {
      return false;
    }
    delay(20);
    const uint8_t registers[][2] = {
        {0x00, 0x00}, {0x00, 0x80}, {0x01, 0x3f}, {0x02, 0x00}, {0x03, 0x10}, {0x04, 0x10}, {0x05, 0x00}, {0x06, 0x03}, {0x07, 0x00}, {0x08, 0xff}, {0x09, 0x0c}, {0x0a, 0x0c}, {0x0d, 0x01}, {0x0e, 0x02}, {0x12, 0x00}, {0x13, 0x10}, {0x1c, 0x6a}, {0x37, 0x08}, {0x32, kCodecVolume20Percent}};
    for (const auto& entry: registers) {
      if (!writeRegister(i2cMutex, entry[0], entry[1])) {
        return false;
      }
    }
    return true;
  }

  void snapshot(bool& alarm, bool& usbOnly) {
    portENTER_CRITICAL(&stateLock_);
    alarm = alarm_;
    usbOnly = usbOnly_;
    portEXIT_CRITICAL(&stateLock_);
  }

  static void taskEntry(void* arg) {
    static_cast<AlarmAudio*>(arg)->run();
  }

  void run() {
    bool wasAlarm = false;
    uint32_t alarmStartedAt = 0;
    uint32_t frame = 0;
    int16_t chunk[kFramesPerChunk * 2] = {};
    for (;;) {
      bool alarm = false;
      bool usbOnly = true;
      snapshot(alarm, usbOnly);
      const uint32_t now = millis();
      if (alarm && !wasAlarm) {
        alarmStartedAt = now;
      }
      wasAlarm = alarm;
      if (!AlarmTone::sounding(alarm, alarmStartedAt, now)) {
        const uint32_t wait = alarm ? AlarmTone::untilNextBurst(alarmStartedAt, now) : kAlarmPollMs;
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait ? wait : kAlarmPollMs));
        continue;
      }
      bool outputFailed = false;
      for (uint32_t burstFrame = 0; burstFrame < AlarmTone::kSampleRate * AlarmTone::kBurstMs / 1000; burstFrame += kFramesPerChunk) {
        snapshot(alarm, usbOnly);
        if (!AlarmTone::sounding(alarm, alarmStartedAt, millis())) {
          break;
        }
        for (size_t i = 0; i < kFramesPerChunk; ++i) {
          const int16_t value = AlarmTone::sample(frame++, usbOnly);
          chunk[i * 2] = value;
          chunk[i * 2 + 1] = value;
        }
        if (i2s_.write(chunk, sizeof(chunk)) != sizeof(chunk)) {
          Serial.printf("WARN: alarm audio write failed (%d)\n", i2s_.lastError());
          outputFailed = true;
          break;
        }
      }
      if (outputFailed) {
        i2s_.end();
        for (;;) {
          ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        }
      }
    }
  }

  static constexpr uint32_t kAlarmPollMs = 1000;
};
