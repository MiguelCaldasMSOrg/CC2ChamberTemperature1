#pragma once
#include <stdint.h>

namespace BatteryFreePmic {
// This controller has no cell: disable only the PMIC's battery charge/fuel-gauge
// blocks and select an external TS input with its current source off. Read-back
// checks make startup report when the requested power configuration did not stick.
constexpr uint8_t address = 0x34;
constexpr uint8_t chipIdRegister = 0x03;
constexpr uint8_t chipId = 0x4a;
constexpr uint8_t moduleRegister = 0x18;
constexpr uint8_t batteryModules = 0x0e;
constexpr uint8_t tsRegister = 0x50;
constexpr uint8_t tsMask = 0x1c;
constexpr uint8_t tsExternalNoCurrent = 0x10;

enum class Result : uint8_t { OK, IDENTIFICATION, MODULE_READ, MODULE_WRITE, MODULE_VERIFY, TS_READ, TS_WRITE, TS_VERIFY };

template <typename Bus> Result configure(Bus& bus) {
  int value = bus.read(chipIdRegister);
  if (value != chipId) {
    return Result::IDENTIFICATION;
  }
  value = bus.read(moduleRegister);
  if (value < 0) {
    return Result::MODULE_READ;
  }
  if (!bus.write(moduleRegister, static_cast<uint8_t>(value & ~batteryModules))) {
    return Result::MODULE_WRITE;
  }
  value = bus.read(moduleRegister);
  if (value < 0 || (value & batteryModules)) {
    return Result::MODULE_VERIFY;
  }

  value = bus.read(tsRegister);
  if (value < 0) {
    return Result::TS_READ;
  }
  if (!bus.write(tsRegister, static_cast<uint8_t>((value & ~tsMask) | tsExternalNoCurrent))) {
    return Result::TS_WRITE;
  }
  value = bus.read(tsRegister);
  if (value < 0 || (value & tsMask) != tsExternalNoCurrent) {
    return Result::TS_VERIFY;
  }
  return Result::OK;
}
}
