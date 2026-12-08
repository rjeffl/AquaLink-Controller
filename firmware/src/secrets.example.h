// SPDX-License-Identifier: MIT
//
// Template for firmware/src/secrets.h, which is git-ignored. Copy this file to secrets.h
// and fill it in on your own machine:
//
//     cp firmware/src/secrets.example.h firmware/src/secrets.h
//
// AquaLink keeps credentials in NVS, not in the image (contract §1.4, PRD FR-DX6). They are
// set from the panel or the service console and never travel over MQTT. These values are
// only bench-provisioning defaults: firmware may copy them into NVS on a first boot when
// NVS holds none, and NVS wins from then on. The build works without secrets.h; code that
// reads it guards with __has_include("secrets.h").
//
// Never commit secrets.h, and never put a production password in this template.

#pragma once

// WiFi (2.4 GHz). The StamPLC's ESP32-S3 has no 5 GHz radio.
#define AQUALINK_WIFI_SSID      "your-ssid"
#define AQUALINK_WIFI_PASSWORD  "your-wifi-password"

// MQTT broker (contract §1.4). AquaLink connects as its own broker user, never HA's.
#define AQUALINK_MQTT_HOST      "192.0.2.10"   // broker host name or IP
#define AQUALINK_MQTT_PORT      1883
#define AQUALINK_MQTT_USER      "aqualink"
#define AQUALINK_MQTT_PASSWORD  "change-me"

// Service console and OTA upload password (FR-DX6, FR-C5). 8 to 63 characters, no spaces.
// Seeded only when NVS has none, and never while it's still "change-me".
#define AQUALINK_CONSOLE_PASSWORD "change-me"
