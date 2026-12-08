// SPDX-License-Identifier: MIT
//
// Broker connection, LWT and publish throttling (contract §1.4, §1.5).
//
// FW-07 built these in the comms task (app/tasks.cpp), on espMqttClient's synchronous
// client. The Arduino-free parts are comms/commands, comms/payloads, comms/discovery,
// comms/away and comms/publish_gate. Nothing lives in this header.

#pragma once
