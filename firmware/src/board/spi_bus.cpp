// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Robert J. Lee
//
// The one SPI lock. Copied from GateLink (THIRD-PARTY.md); task FW-01.

#include "spi_bus.h"

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

namespace aqualink {
namespace {

// Static, so the mutex never comes from the heap.
StaticSemaphore_t g_storage;
SemaphoreHandle_t g_bus = nullptr;

}  // namespace

void spi_bus_init() {
  if (g_bus == nullptr) g_bus = xSemaphoreCreateMutexStatic(&g_storage);
}

SpiLock::SpiLock() { xSemaphoreTake(g_bus, portMAX_DELAY); }

SpiLock::~SpiLock() { xSemaphoreGive(g_bus); }

}  // namespace aqualink
