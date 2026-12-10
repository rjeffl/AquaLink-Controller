// SPDX-License-Identifier: MIT
//
// The five tasks of PRD §7.2. Tasks FW-06, FW-07, FW-08, FW-10 and FW-19. The header has the layout.

#include "app/tasks.h"

#include <Arduino.h>
#include <WiFi.h>
#include <espMqttClient.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <algorithm>
#include <cstring>

#include "board/board_stamplc.h"
#include "board/debounce.h"
#include "board/rs485_esp.h"
#include "board/watchdog.h"
#include "comms/away.h"
#include "comms/commands.h"
#include "comms/discovery.h"
#include "comms/modbus.h"
#include "comms/payloads.h"
#include "comms/publish_gate.h"
#include "config/config.h"
#include "log/log.h"
#include "logic/alerts.h"
#include "logic/sim_plant.h"
#include "service/console.h"
#include "service/console_cmd.h"
#include "service/ota_esp.h"
#include "service/trial_boot.h"
#include "storage/nvs_backend_esp.h"
#include "storage/nvs_store.h"
#include "ui/buttons.h"
#include "ui/confirm.h"
#include "ui/display.h"

#ifndef AQUALINK_SIM
#define AQUALINK_SIM 0
#endif

// Bench-provisioning defaults only (secrets.example.h): copied into NVS on a boot that
// finds no network settings there. NVS wins from then on.
#if __has_include("secrets.h")
#include "secrets.h"
#define AQUALINK_HAVE_SECRETS 1
#else
#define AQUALINK_HAVE_SECRETS 0
#endif

namespace aqualink::app {

namespace {

constexpr uint8_t kValveRelayMask = 0x01;  // K1, Relay 1 (FR-V1)

// --- shared model, under g_model ----------------------------------------------------------
storage::EspNvsBackend g_nvs;
config::Config         g_cfg;
storage::ConfigStore   g_cfg_store(g_nvs, g_cfg);
alerts::AlertRegistry  g_alerts;
controller::Controller g_ctl(g_cfg, g_nvs, g_alerts);
clock::Clock           g_clock;  // logic task only, after start()
SemaphoreHandle_t      g_model = nullptr;

// --- queues -------------------------------------------------------------------------------
enum class PanelAction : uint8_t { Clear, Shutdown, Enable };

struct LogLine {
  uint8_t len;
  char    text[log::kMaxLine];
};

QueueHandle_t q_di     = nullptr;  // controller::DiFrame, mailbox
QueueHandle_t q_out    = nullptr;  // interlock::Outputs, mailbox
QueueHandle_t q_state  = nullptr;  // controller::Snapshot, mailbox
QueueHandle_t q_btn    = nullptr;  // uint8_t button bits
QueueHandle_t q_panel  = nullptr;  // PanelAction, written by ui only
QueueHandle_t q_cmd    = nullptr;  // console::Command
QueueHandle_t q_sim    = nullptr;  // console::Command (Kind::Sim)
QueueHandle_t q_log    = nullptr;  // LogLine
QueueHandle_t q_mqtt   = nullptr;  // MqttRequest, comms -> logic
QueueHandle_t q_result = nullptr;  // MqttResult, logic -> comms
QueueHandle_t q_health = nullptr;  // comms::HealthAlerts, mailbox
QueueHandle_t q_net    = nullptr;  // ui::NetView, mailbox, comms -> ui
QueueHandle_t q_mb     = nullptr;  // modbus::View, mailbox, io -> comms
QueueHandle_t q_mbcmd  = nullptr;  // uint32_t commissioning baud, comms -> io
volatile uint32_t g_log_dropped = 0;
volatile uint32_t g_comms_beat  = 0;  // millis() of the comms task's last pass
volatile bool     g_broker_seen = false;  // comms reached the broker since boot (FR-C5)
bool              g_trial       = false;  // this image boots on trial; logic task only

// A validated MQTT command on its way to logic (§4.7 step 7), and its final result.
struct MqttRequest {
  comms::Inbound in;
  char           topic[16];
  uint8_t        payload[64];
  uint8_t        len;
};
struct MqttResult {
  char    topic[16];
  uint8_t payload[64];
  uint8_t len;
  char    result[10];
  char    reason[48];
};

// Only the comms task calls this, and it must run on the USB interrupt's core: see start().
void serial_write(const char* line, size_t len) {
  Serial.write(reinterpret_cast<const uint8_t*>(line), len);
}

void queued_sink(const char* line, size_t len) {
  if (q_log == nullptr) {
    serial_write(line, len);
    return;
  }
  LogLine l;
  l.len = static_cast<uint8_t>(len > sizeof l.text ? sizeof l.text : len);
  std::memcpy(l.text, line, l.len);
  if (xQueueSend(q_log, &l, 0) != pdTRUE) g_log_dropped = g_log_dropped + 1;
}

// Console replies bypass the level filter.
void reply(const char* text) {
  char line[log::kMaxLine];
  int  n = snprintf(line, sizeof line, "> %s\n", text);
  if (n > 0) queued_sink(line, static_cast<size_t>(n) < sizeof line ? n : sizeof line - 1);
}

// --- io -----------------------------------------------------------------------------------

void io_task(void*) {
  board_i2c_claim();
  watchdog_subscribe();

  // IN5-IN8 read 0 until their direction register is written (GateLink, 2026-10-24).
  uint8_t port1 = 0;
  if (board_redirect_port1_inputs(&port1)) {
    LOG_I("io", "in5_8_redirect=ok port1=0x%02x", port1);
  } else {
    LOG_E("io", "in5_8_redirect=failed");
  }

  // The Waveshare on PWR-485 (FR-P1): one FC04 read a pass, collected on the next.
  static EspRs485Port   rs485;
  static modbus::Master mb(rs485);
  mb.begin(millis());

  debounce::Debouncer di;
  sim::Plant          plant;
  interlock::Outputs  want{false, false};
  interlock::Outputs  written{false, false};
  uint32_t            pass         = 0;
  uint32_t            write_errors = 0;
  bool                first        = true;
  TickType_t          last         = xTaskGetTickCount();

  for (;;) {
    xQueuePeek(q_out, &want, 0);

    // Inputs.
    uint8_t raw = 0;
    bool    ok;
    if (AQUALINK_SIM) {
      console::Command c;
      while (xQueueReceive(q_sim, &c, 0) == pdTRUE) {
        const bool v = c.arg != 0;
        switch (c.knob) {
          case console::SimKnob::Lamp:  plant.lamp_ok = v;       break;
          case console::SimKnob::Fuse:  plant.fuse_ok = v;       break;
          case console::SimKnob::Wire:  plant.valve_wire_ok = v; break;
          case console::SimKnob::Nc:    plant.nc_open = !v;      break;
          case console::SimKnob::Pump:  plant.pump = v;          break;
          case console::SimKnob::Mains: plant.mains = v;         break;
        }
      }
      raw = plant.inputs(want, millis() / 1000);
      ok  = true;
    } else {
      ok = board_read_inputs(&raw);
    }
    if (ok) {
      di.sample(raw);
    } else {
      di.readFailed();
    }
    const controller::DiFrame frame{di.levels(), di.valid()};
    xQueueOverwrite(q_di, &frame);

    // Outputs: on change, and re-asserted once a second. Valve first, so a close never
    // waits behind the AC write. A sim build holds both off (FR-DX1).
    interlock::Outputs drive = AQUALINK_SIM ? interlock::Outputs{false, false} : want;
    if (first || drive.valve_relay != written.valve_relay ||
        drive.uv_power != written.uv_power || pass % debounce::kIoRateHz == 0) {
      const bool v_ok = board_write_relays(drive.valve_relay ? kValveRelayMask : 0);
      const bool a_ok = board_write_ac_relay(drive.uv_power);
      if (v_ok && a_ok) {
        if (first || drive.valve_relay != written.valve_relay ||
            drive.uv_power != written.uv_power) {
          LOG_I("io", "relays valve=%d uv=%d", drive.valve_relay, drive.uv_power);
        }
        written = drive;
        first   = false;
      } else if (write_errors++ % 25 == 0) {
        LOG_E("io", "relay write failed valve=%d ac=%d count=%u", v_ok, a_ok,
              static_cast<unsigned>(write_errors));
      }
    }

    // Modbus: never waits; see comms/modbus.h.
    uint32_t from_baud = 0;
    if (xQueueReceive(q_mbcmd, &from_baud, 0) == pdTRUE && !mb.startCommission(from_baud)) {
      LOG_W("modbus", "commission refused baud=%u", static_cast<unsigned>(from_baud));
    }
    mb.tick(millis());
    xQueueOverwrite(q_mb, &mb.view());

    // Buttons: on expander A, so read here and passed on.
    const uint8_t pressed = board_poll_buttons();
    if (pressed != 0) xQueueSend(q_btn, &pressed, 0);

    ++pass;
    watchdog_feed();
    vTaskDelayUntil(&last, pdMS_TO_TICKS(1000 / debounce::kIoRateHz));
  }
}

// --- logic --------------------------------------------------------------------------------

// Bounded copy, always terminated.
void copy_str(char* dst, size_t cap, const char* src) {
  const size_t n = std::min(std::strlen(src), cap - 1);
  std::memcpy(dst, src, n);
  dst[n] = '\0';
}

void run_command(const console::Command& c, clock::Now now) {
  char msg[160];
  switch (c.kind) {
    case console::Kind::Uv: {
      const auto r = g_ctl.uvCommand(static_cast<interlock::UvCmd>(c.arg), now);
      snprintf(msg, sizeof msg, "uv %s %s", interlock::wire(r.result), r.reason);
      reply(msg);
      break;
    }
    case console::Kind::Valve: {
      const auto r = g_ctl.valveCommand(static_cast<interlock::ValveCmd>(c.arg), now);
      snprintf(msg, sizeof msg, "valve %s %s", interlock::wire(r.result), r.reason);
      reply(msg);
      break;
    }
    case console::Kind::LampReplaced:
      reply(g_ctl.lampReplaced(now) ? "lamp replaced, saved" : "lamp replaced, save failed");
      break;
    case console::Kind::Ack: {
      const auto r = g_ctl.ack(c.alert, alerts::AckSource::Remote, now);
      reply(r == alerts::AckResult::Ok              ? "acked"
            : r == alerts::AckResult::RequiresPanel ? "rejected: requires_panel"
                                                    : "not listed");
      break;
    }
    case console::Kind::AckAll:
      snprintf(msg, sizeof msg, "acked %u", static_cast<unsigned>(
                                                g_ctl.ackAllInfo(alerts::AckSource::Remote, now)));
      reply(msg);
      break;
    case console::Kind::Control:
      g_ctl.setControlMode(static_cast<config::ControlMode>(c.arg));
      snprintf(msg, sizeof msg, "control_mode=%s",
               config::wire(static_cast<config::ControlMode>(c.arg)));
      reply(msg);
      break;
    case console::Kind::NetWifi:
    case console::Kind::NetMqtt: {
      config::NetSettings n = g_cfg.net();
      // The parser already bounded each value to its field.
      if (c.kind == console::Kind::NetWifi) {
        copy_str(n.wifi_ssid, sizeof n.wifi_ssid, c.s1);
        copy_str(n.wifi_pass, sizeof n.wifi_pass, c.s2);
      } else {
        copy_str(n.mqtt_host, sizeof n.mqtt_host, c.s1);
        n.mqtt_port = c.port;
        copy_str(n.mqtt_user, sizeof n.mqtt_user, c.s2);
        copy_str(n.mqtt_pass, sizeof n.mqtt_pass, c.s3);
      }
      // Never log the values: they include passwords (contract §1.5).
      reply(g_cfg.setNet(n) ? "net saved; reconnecting" : "rejected: invalid value");
      break;
    }
    case console::Kind::NetShow: {
      const config::NetSettings& n = g_cfg.net();
      snprintf(msg, sizeof msg, "wifi ssid=%s pass=%s", n.wifi_ssid,
               n.wifi_pass[0] ? "set" : "none");
      reply(msg);
      snprintf(msg, sizeof msg, "mqtt host=%s port=%u user=%s pass=%s", n.mqtt_host,
               static_cast<unsigned>(n.mqtt_port), n.mqtt_user, n.mqtt_pass[0] ? "set" : "none");
      reply(msg);
      break;
    }
    case console::Kind::DeviceId:
      // Takes effect on the next connect: comms reloads it within 2 s and reconnects.
      reply(g_cfg.setDeviceId(c.s1) ? "device id saved; reconnecting" : "rejected: invalid value");
      break;
    case console::Kind::ConsolePass:
      reply(g_cfg.setConsolePass(c.s1) ? "console password saved" : "rejected: invalid value");
      break;
    case console::Kind::CalSet:
      reply(g_cfg.setCalibration(c.arg, c.cal) ? "calibration saved" : "rejected: invalid value");
      break;
    case console::Kind::CalClear: {
      const config::ChannelCal none{};
      reply(g_cfg.setCalibration(c.arg, none) ? "calibration cleared" : "rejected");
      break;
    }
    case console::Kind::CalShow:
      for (size_t ch = 0; ch < config::kCalChannels; ++ch) {
        const config::ChannelCal& cal = g_cfg.calibration(ch);
        int n = snprintf(msg, sizeof msg, "p%u", static_cast<unsigned>(ch + 1));
        if (cal.n == 0) snprintf(msg + n, sizeof msg - n, " uncalibrated");
        for (size_t i = 0; i < cal.n && n > 0 && static_cast<size_t>(n) < sizeof msg; ++i) {
          n += snprintf(msg + n, sizeof msg - n, " %.3f:%.1f", static_cast<double>(cal.pts[i].volts),
                        static_cast<double>(cal.pts[i].psi));
        }
        reply(msg);
      }
      break;
    case console::Kind::Reboot:
      // Commit what's pending first, as before an OTA reboot.
      g_ctl.flush(now);
      g_cfg_store.flush(static_cast<uint32_t>(g_clock.monoMs()));
      reply("rebooting");
      vTaskDelay(pdMS_TO_TICKS(200));  // let comms drain the reply
      ESP.restart();
      break;
    default:
      break;
  }
}

// §4.7 step 7 and the effect, for a command that passed validation in comms.
void run_mqtt(const MqttRequest& rq, clock::Now now) {
  MqttResult r{};
  std::memcpy(r.topic, rq.topic, sizeof r.topic);
  std::memcpy(r.payload, rq.payload, rq.len);
  r.len = rq.len;
  const char* result = "accepted";
  const char* reason = "";
  switch (rq.in.action) {
    case comms::Action::Uv: {
      const auto cr = g_ctl.uvCommand(static_cast<interlock::UvCmd>(rq.in.arg), now);
      result        = interlock::wire(cr.result);
      reason        = cr.reason;
      break;
    }
    case comms::Action::Valve: {
      const auto cr = g_ctl.valveCommand(static_cast<interlock::ValveCmd>(rq.in.arg), now);
      result        = interlock::wire(cr.result);
      reason        = cr.reason;
      break;
    }
    case comms::Action::Ack:
      switch (g_ctl.ack(rq.in.alert, alerts::AckSource::Remote, now)) {
        case alerts::AckResult::Ok:            break;
        case alerts::AckResult::NotListed:     result = "rejected"; reason = "unknown_value";  break;
        case alerts::AckResult::RequiresPanel: result = "rejected"; reason = "requires_panel"; break;
      }
      break;
    case comms::Action::AckInfoAlerts:
      if (g_ctl.ackAllInfo(alerts::AckSource::Remote, now) == 0) result = "ignored";
      break;
    case comms::Action::LampReplaced:
      g_ctl.lampReplaced(now);
      break;
    default:
      result = "rejected";
      reason = "unknown_value";
      break;
  }
  std::snprintf(r.result, sizeof r.result, "%s", result);
  std::snprintf(r.reason, sizeof r.reason, "%s", reason);
  LOG_I("logic", "mqtt %s -> %s %s", rq.topic, r.result, r.reason);
  xQueueSend(q_result, &r, 0);
}

void logic_task(void*) {
  watchdog_subscribe();
  TickType_t last = xTaskGetTickCount();
  for (;;) {
    g_clock.update(millis());
    const clock::Now now = g_clock.now();

    controller::DiFrame di{0, 0};
    xQueuePeek(q_di, &di, 0);

    xSemaphoreTake(g_model, portMAX_DELAY);
    PanelAction pa;
    while (xQueueReceive(q_panel, &pa, 0) == pdTRUE) {
      switch (pa) {
        case PanelAction::Clear:
          LOG_W("logic", "panel clear");
          g_ctl.panelClear(now);
          break;
        case PanelAction::Shutdown:
          LOG_W("logic", "panel shutdown");
          g_ctl.panelShutdown(now);
          break;
        case PanelAction::Enable:
          LOG_W("logic", "panel enable");
          g_ctl.panelEnable(now);
          break;
      }
    }
    console::Command c;
    while (xQueueReceive(q_cmd, &c, 0) == pdTRUE) run_command(c, now);
    MqttRequest rq;
    while (xQueueReceive(q_mqtt, &rq, 0) == pdTRUE) run_mqtt(rq, now);

    g_ctl.tick(di, now);
    const interlock::Outputs   out  = g_ctl.outputs();
    const controller::Snapshot snap = g_ctl.snapshot(now);
    static comms::HealthAlerts health;
    health.count = g_alerts.snapshot(health.recs, comms::kHealthMaxAlerts);
    xSemaphoreGive(g_model);

    xQueueOverwrite(q_out, &out);
    xQueueOverwrite(q_state, &snap);
    xQueueOverwrite(q_health, &health);

    // Trial boot after an OTA (FR-C5): good once the broker is reached, else roll back.
    if (g_trial) {
      switch (trial::decide(true, g_broker_seen, millis())) {
        case trial::Verdict::MarkGood:
          ota::mark_good();
          g_trial = false;
          LOG_I("logic", "ota image marked good slot=%s", ota::running_label());
          break;
        case trial::Verdict::RollBack:
          LOG_E("logic", "ota trial failed: no broker in %u s; rolling back",
                static_cast<unsigned>(trial::kTrialTimeoutMs / 1000));
          xSemaphoreTake(g_model, portMAX_DELAY);
          g_ctl.flush(now);
          g_cfg_store.flush(static_cast<uint32_t>(g_clock.monoMs()));
          xSemaphoreGive(g_model);
          vTaskDelay(pdMS_TO_TICKS(200));  // let comms drain the line
          ota::roll_back();
        default:
          break;
      }
    }

    // Comms is off the watchdog (it blocks on the network by design); say so if it stalls.
    static uint32_t warned_at = 0;
    const uint32_t  ms        = millis();
    if (ms - g_comms_beat > 60000 && ms - warned_at > 60000) {
      warned_at = ms;
      LOG_W("logic", "comms stalled for %u s", static_cast<unsigned>((ms - g_comms_beat) / 1000));
    }
    watchdog_feed();
    vTaskDelayUntil(&last, pdMS_TO_TICKS(500));
  }
}

// --- ui -----------------------------------------------------------------------------------

// FR-UI1 to FR-UI4. Works with the network down: presses go from io to here to logic, and
// nothing on the way waits on comms.
void ui_task(void*) {
  watchdog_subscribe();
  ui::Panel            panel;
  controller::Snapshot snap{};
  bool                 have = false;
  static comms::HealthAlerts health;  // ~1.4 KB: off the stack
  ui::NetView          net{};
  bool                 have_net   = false;
  ui::Screen           screen{};
  ui::Screen           shown{};
  bool                 drawn_once = false;
  TickType_t           last       = xTaskGetTickCount();

  for (;;) {
    if (xQueuePeek(q_state, &snap, 0) == pdTRUE) have = true;
    xQueuePeek(q_health, &health, 0);
    if (xQueuePeek(q_net, &net, 0) == pdTRUE) have_net = true;
    const uint32_t ms = millis();

    uint8_t bits = 0;
    while (xQueueReceive(q_btn, &bits, 0) == pdTRUE) {
      static constexpr ui::Button kOrder[] = {ui::Button::A, ui::Button::B, ui::Button::C};
      for (int i = 0; i < 3; ++i) {
        if (!(bits & (1u << i))) continue;
        const ui::Action a = panel.press(kOrder[i], ms, have && snap.shutdown_held,
                                         have && snap.any_latch);
        PanelAction pa;
        bool        send = true;
        switch (a) {
          case ui::Action::ClearLatches: pa = PanelAction::Clear;    break;
          case ui::Action::Shutdown:     pa = PanelAction::Shutdown; break;
          case ui::Action::Enable:       pa = PanelAction::Enable;   break;
          case ui::Action::None:         send = false;               break;
        }
        if (send && xQueueSend(q_panel, &pa, 0) != pdTRUE) LOG_E("ui", "panel action dropped");
      }
    }

    const ui::PanelInputs pin = have ? ui::PanelInputs{snap.rollup, snap.notify_seq, snap.buzzer}
                                     : ui::PanelInputs{alerts::Rollup::Ok, 0, false};
    const ui::Beep        beep = panel.poll(ms, pin);
    if (beep == ui::Beep::Alarm) board_beep(2000, 300);
    if (beep == ui::Beep::Chirp) board_beep(1000, 80);

    const size_t   n_recs = std::min(health.count, comms::kHealthMaxAlerts);
    const ui::View view{have ? &snap : nullptr, health.recs, n_recs, health.count,
                        have_net ? &net : nullptr, panel.armed(), AQUALINK_SIM != 0};
    ui::render(panel.page(), view, &screen);
    for (size_t r = 0; r < ui::kRows; ++r) {
      if (!drawn_once || std::strcmp(screen.line[r], shown.line[r]) != 0 ||
          screen.alert[r] != shown.alert[r]) {
        board_show_line(r, screen.line[r], screen.alert[r]);
      }
    }
    shown      = screen;
    drawn_once = true;

    watchdog_feed();
    vTaskDelayUntil(&last, pdMS_TO_TICKS(100));
  }
}

// --- comms --------------------------------------------------------------------------------

void print_status() {
  controller::Snapshot s{};
  if (xQueuePeek(q_state, &s, 0) != pdTRUE) {
    reply("no state yet");
    return;
  }
  char m[log::kMaxLine - 4];
  snprintf(m, sizeof m, "health=%s %s", alerts::wire(s.rollup), s.rollup_reason);
  reply(m);
  snprintf(m, sizeof m, "uv mode=%s state=%s power=%d ready=%d pending_s=%ld latch=%d/%d",
           interlock::wire(s.uv.mode), interlock::wire(s.uv.state), s.uv.power, s.uv.ready,
           static_cast<long>(s.uv.pending_s), s.uv.fault_latched, s.uv.sense_fault_latched);
  reply(m);
  snprintf(m, sizeof m, "valve mode=%s state=%s relay=%d closed=%s dwell_s=%ld latch=%d/%d",
           interlock::wire(s.valve.mode), interlock::wire(s.valve.state), s.valve.relay,
           interlock::wire(s.valve.closed_reason), static_cast<long>(s.valve.dwell_s),
           s.valve.circuit_fault_latched, s.valve.branch_fault_latched);
  reply(m);
  snprintf(m, sizeof m, "lamp h=%u.%u d=%u starts=%u status=%s pump=%d mains=%d",
           static_cast<unsigned>(s.lamp.lamp_h_tenths / 10),
           static_cast<unsigned>(s.lamp.lamp_h_tenths % 10), static_cast<unsigned>(s.lamp.lamp_d),
           static_cast<unsigned>(s.lamp.starts), lamp::wire(s.lamp.status), s.pump_on, s.mains);
  reply(m);
  snprintf(m, sizeof m, "control=%s boot=%s di=0x%02x valid=0x%02x uptime_s=%u log_dropped=%u",
           config::wire(s.control_mode), controller::wire(s.boot_reason), s.di_levels,
           s.di_valid, static_cast<unsigned>(s.mono_s), static_cast<unsigned>(g_log_dropped));
  reply(m);
}

void print_modbus() {
  static modbus::View v;
  if (xQueuePeek(q_mb, &v, 0) != pdTRUE) {
    reply("no modbus view yet");
    return;
  }
  char m[log::kMaxLine - 4];
  snprintf(m, sizeof m,
           "modbus baud=%u comm=%s polls=%u ok=%u timeouts=%u crc=%u exc=%u frame=%u",
           static_cast<unsigned>(v.baud), v.comm_ok() ? "ok" : "failing",
           static_cast<unsigned>(v.polls), static_cast<unsigned>(v.ok),
           static_cast<unsigned>(v.timeouts), static_cast<unsigned>(v.crc),
           static_cast<unsigned>(v.exceptions), static_cast<unsigned>(v.frames));
  reply(m);
  snprintf(m, sizeof m, "version=%u.%02u commission=%s %s", static_cast<unsigned>(v.version / 100),
           static_cast<unsigned>(v.version % 100), modbus::wire(v.commission), v.commission_note);
  reply(m);
  if (!v.have) {
    reply("no good read yet");
    return;
  }
  for (uint8_t ch = 0; ch < modbus::ws::kChannels; ++ch) {
    snprintf(m, sizeof m, "ai%u mv=%u age_ms=%u changes=%u", static_cast<unsigned>(ch + 1),
             static_cast<unsigned>(v.regs[ch]), static_cast<unsigned>(v.age_ms(ch)),
             static_cast<unsigned>(v.changes[ch]));
    reply(m);
  }
}

void handle_line(const char* line, bool net) {
  const console::Command c = console::parse(line);
  switch (c.kind) {
    case console::Kind::None:
      return;
    case console::Kind::Unknown:
      reply("unknown command; try help");
      return;
    case console::Kind::Help:
      reply("status | reboot | quit | uv on|off|auto | valve open|closed|auto");
      reply("lamp replaced | ack <id> | ack all | control manual|auto confirm");
      reply("net show | net wifi <ssid> [<pass>] confirm");
      reply("net mqtt <host> <port> <user> [<pass>] confirm");
      reply("device id <id> confirm | console password <pass> confirm");
      reply("cal show | cal p1|p2 <volts>:<psi> ... confirm | cal p1|p2 clear confirm");
      reply("log on|off | log level error|warn|info|debug|trace");
      reply("ota status | ota begin <size> <sig> confirm (scripts/ota_upload.py)");
      reply("modbus show | modbus commission <current baud> confirm");
      if (AQUALINK_SIM) {
        reply("sim lamp good|bad | sim fuse ok|blown | sim wire ok|cut | sim nc ok|open");
        reply("sim pump on|off | sim mains on|off");
      }
      reply("Latched faults clear only at the panel: C, then C again within 5 s");
      return;
    case console::Kind::Status:
      print_status();
      return;
    case console::Kind::Quit:
      if (net) {
        reply("bye");
        netcon::close_session();
      } else {
        reply("not a network session");
      }
      return;
    case console::Kind::LogStream:
      if (net) {
        netcon::set_stream(c.arg != 0);
        reply(c.arg ? "log stream on" : "log stream off");
      } else {
        reply("the serial console always streams");
      }
      return;
    case console::Kind::LogLevel: {
      const auto lv = static_cast<log::Level>(c.arg);
      log::set_level(lv);
      char m[32];
      snprintf(m, sizeof m, "log level %c", log::level_letter(lv));
      reply(m);
      return;
    }
    case console::Kind::OtaStatus: {
      char m[96];
      char st[48];
      netcon::ota_status(st, sizeof st);
      snprintf(m, sizeof m, "running=%s trial=%d upload=%s", ota::running_label(),
               ota::running_pending(), st);
      reply(m);
      return;
    }
    case console::Kind::OtaBegin: {
      const char* why = "";
      if (!net) {
        reply("rejected: network console only");
      } else if (netcon::ota_begin(c.size, c.sig, millis(), &why)) {
        char m[48];
        snprintf(m, sizeof m, "ota ready: send %u bytes", static_cast<unsigned>(c.size));
        reply(m);
      } else {
        char m[80];
        snprintf(m, sizeof m, "ota rejected: %s", why);
        reply(m);
      }
      return;
    }
    case console::Kind::ModbusShow:
      print_modbus();
      return;
    case console::Kind::ModbusCommission: {
      const uint32_t baud = c.size;
      if (xQueueSend(q_mbcmd, &baud, 0) != pdTRUE) {
        reply("busy");
        return;
      }
      char m[96];
      snprintf(m, sizeof m, "commissioning from %u baud: see the log, then modbus show",
               static_cast<unsigned>(baud));
      reply(m);
      return;
    }
    case console::Kind::Sim:
      if (!AQUALINK_SIM) {
        reply("not a simulation build (stamplc_sim)");
        return;
      }
      xQueueSend(q_sim, &c, 0);
      reply("ok");
      return;
    default:
      if (xQueueSend(q_cmd, &c, 0) != pdTRUE) reply("busy");
      return;
  }
}

void net_line(const char* line) { handle_line(line, true); }

// --- comms: Wi-Fi and MQTT (contract §1) ------------------------------------------------

struct Link {
  espMqttClient        mqtt{espMqttClientTypes::UseInternalTask::NO};
  config::NetSettings  net{};          // the settings in use
  char                 device_id[config::kDeviceIdMax + 1] = {};
  char                 base[48]   = {};  // "aqualink/<id>/"
  char                 will[64]   = {};
  char                 fw[48]     = {};
  char                 console_pass[config::kConsolePassMax + 1] = {};
  uint32_t             away_stale_s  = 1800;
  bool                 diag_raw      = false;  // FR-DX2
  uint32_t             next_diag_ms  = 0;
  bool                 wifi_started  = false;
  uint32_t             next_try_ms   = 0;
  uint32_t             backoff_ms    = 2000;
  bool                 just_connected = false;
  bool                 force_all     = false;
  comms::AwayTracker   away;
  comms::TopicGate     gate_uv, gate_valve, gate_pump, gate_health;
  // Reassembly of a message the client hands over in pieces.
  uint8_t              in_buf[comms::kConfigMaxBytes];
  char                 in_topic[96]  = {};
  size_t               in_total      = 0;
  bool                 in_overflow   = false;
};
Link g_link;

char g_out[comms::kStateMaxBytes + 64];
char g_cmp[comms::kStateMaxBytes + 64];
char g_disc[comms::kDiscoveryMaxBytes];

void topic(char* out, size_t cap, const char* rel) { snprintf(out, cap, "%s%s", g_link.base, rel); }

void publish_event(const char* rel, const uint8_t* p, size_t len, const char* result,
                   const char* reason) {
  if (!g_link.mqtt.connected()) return;
  controller::Snapshot s{};
  xQueuePeek(q_state, &s, 0);
  const clock::Now now{static_cast<uint32_t>(millis() / 1000), s.unix_s};
  char             buf[512];
  const size_t     n = comms::build_event(rel, p, len, result, reason, now, buf, sizeof buf);
  char             t[96];
  topic(t, sizeof t, "event/command");
  if (n > 0) g_link.mqtt.publish(t, 1, false, reinterpret_cast<const uint8_t*>(buf), n);
}

void handle_message(const char* full_topic, const uint8_t* p, size_t len) {
  const size_t base_len = std::strlen(g_link.base);
  if (std::strcmp(full_topic, "homeassistant/status") == 0) {
    const bool online = len == 6 && std::memcmp(p, "online", 6) == 0;
    g_link.away.onHaStatus(online);
    if (online) {
      g_link.force_all = true;  // HA birth: Discovery and every state within 5 s (§1.4)
      LOG_I("comms", "ha birth");
    }
    return;
  }
  if (std::strncmp(full_topic, g_link.base, base_len) != 0) return;
  const char* rel = full_topic + base_len;
  if (std::strncmp(rel, "cmd/", 4) != 0) return;

  const comms::Inbound in = comms::validate(rel, p, len);
  if (in.action == comms::Action::None) {
    LOG_W("comms", "rejected %s %s", rel, in.code);  // FR-A5
    publish_event(rel, p, len, "rejected", in.code);
    return;
  }
  if (in.action == comms::Action::Away) {
    const bool changed = g_link.away.onAway(in.arg != 0, millis() / 1000);
    // A heartbeat that changes nothing is `ignored` and not published (§3.9).
    if (changed) publish_event(rel, p, len, "accepted", "");
    return;
  }
  MqttRequest rq{};
  rq.in = in;
  snprintf(rq.topic, sizeof rq.topic, "%s", rel);
  rq.len = static_cast<uint8_t>(len < sizeof rq.payload ? len : sizeof rq.payload);
  std::memcpy(rq.payload, p, rq.len);
  if (xQueueSend(q_mqtt, &rq, 0) != pdTRUE) publish_event(rel, p, len, "rejected", "busy");
}

void on_message(const espMqttClientTypes::MessageProperties&, const char* t, const uint8_t* p,
                size_t len, size_t index, size_t total) {
  if (total == len && index == 0) {
    handle_message(t, p, len);
    return;
  }
  // In pieces: gather up to the largest command; past that it's too large anyway.
  if (index == 0) {
    snprintf(g_link.in_topic, sizeof g_link.in_topic, "%s", t);
    g_link.in_total    = total;
    g_link.in_overflow = total > sizeof g_link.in_buf;
  }
  if (!g_link.in_overflow && index + len <= sizeof g_link.in_buf) {
    std::memcpy(g_link.in_buf + index, p, len);
  }
  if (index + len == total) {
    if (g_link.in_overflow) {
      const char* rel = g_link.in_topic + std::strlen(g_link.base);
      publish_event(rel, p, 0, "rejected", "too_large");
    } else {
      handle_message(g_link.in_topic, g_link.in_buf, total);
    }
  }
}

void link_configure() {
  Link& l = g_link;
  snprintf(l.base, sizeof l.base, "aqualink/%s/", l.device_id);
  snprintf(l.will, sizeof l.will, "%sstatus", l.base);
  l.mqtt.setServer(l.net.mqtt_host, l.net.mqtt_port);
  l.mqtt.setCredentials(l.net.mqtt_user, l.net.mqtt_pass[0] ? l.net.mqtt_pass : nullptr);
  l.mqtt.setClientId(l.device_id);
  l.mqtt.setCleanSession(true);
  l.mqtt.setKeepAlive(30);
  l.mqtt.setWill(l.will, 1, true, "offline");
}

void link_reload() {
  // The settings can change from the console; take a copy under the model lock.
  config::NetSettings net;
  char                id[sizeof g_link.device_id];
  xSemaphoreTake(g_model, portMAX_DELAY);
  net = g_cfg.net();
  snprintf(id, sizeof id, "%s", g_cfg.deviceId());
  g_link.away_stale_s = g_cfg.u32(config::Key::AwayStaleS);
  g_link.diag_raw     = g_cfg.flag(config::Key::DiagRaw);
  snprintf(g_link.console_pass, sizeof g_link.console_pass, "%s", g_cfg.consolePass());
  xSemaphoreGive(g_model);
  if (std::memcmp(&net, &g_link.net, sizeof net) == 0 && std::strcmp(id, g_link.device_id) == 0) {
    return;
  }
  const bool wifi_changed = std::strcmp(net.wifi_ssid, g_link.net.wifi_ssid) != 0 ||
                            std::strcmp(net.wifi_pass, g_link.net.wifi_pass) != 0;
  g_link.net = net;
  snprintf(g_link.device_id, sizeof g_link.device_id, "%s", id);
  if (g_link.mqtt.connected()) g_link.mqtt.disconnect(true);
  link_configure();
  if (wifi_changed && g_link.wifi_started) {
    WiFi.disconnect();
    g_link.wifi_started = false;
  }
  g_link.backoff_ms  = 2000;
  g_link.next_try_ms = 0;
  LOG_I("comms", "net settings loaded configured=%d", config::net_configured(net));
}

void on_connect(bool) { g_link.just_connected = true; }

void on_disconnect(espMqttClientTypes::DisconnectReason reason) {
  LOG_W("comms", "mqtt disconnected reason=%u", static_cast<unsigned>(reason));
}

void publish_states(uint32_t ms) {
  Link& l = g_link;
  controller::Snapshot s{};
  if (xQueuePeek(q_state, &s, 0) != pdTRUE) return;
  const bool force = l.force_all;
  char       t[96];

  struct Item {
    comms::TopicGate* gate;
    const char*       rel;
    size_t (*build)(const controller::Snapshot&, char*, size_t, bool);
  };
  const Item items[] = {{&l.gate_uv, "state/uv", comms::build_uv},
                        {&l.gate_valve, "state/valve", comms::build_valve},
                        {&l.gate_pump, "state/pump", comms::build_pump}};
  for (const Item& it : items) {
    const size_t   nc = it.build(s, g_cmp, sizeof g_cmp, true);
    const uint32_t h  = comms::fnv1a(g_cmp, nc);
    if (!it.gate->due(h, ms, force)) continue;
    const size_t n = it.build(s, g_out, sizeof g_out, false);
    topic(t, sizeof t, it.rel);
    if (n > 0 && l.mqtt.publish(t, 0, false, reinterpret_cast<const uint8_t*>(g_out), n) != 0) {
      it.gate->sent(h, ms);
    }
  }

  static comms::HealthAlerts health;
  xQueuePeek(q_health, &health, 0);
  const uint32_t mono = ms / 1000;
  const comms::AwayView away{l.away.reported(), l.away.effectiveAway(mono, l.away_stale_s),
                             l.away.ageS(mono), l.away.haOnline()};
  char ip[16] = "";
  if (WiFi.status() == WL_CONNECTED) snprintf(ip, sizeof ip, "%s", WiFi.localIP().toString().c_str());
  const comms::DeviceInfo dev{l.fw, config::kSchema,
                              WiFi.status() == WL_CONNECTED ? static_cast<int32_t>(WiFi.RSSI())
                                                            : INT32_MIN,
                              ip};
  const size_t   nc = comms::build_health(s, health, away, dev, g_cmp, sizeof g_cmp, true);
  const uint32_t h  = comms::fnv1a(g_cmp, nc);
  if (l.gate_health.due(h, ms, force)) {
    const size_t n = comms::build_health(s, health, away, dev, g_out, sizeof g_out, false);
    topic(t, sizeof t, "state/health");
    if (n > 0 && l.mqtt.publish(t, 1, true, reinterpret_cast<const uint8_t*>(g_out), n) != 0) {
      l.gate_health.sent(h, ms);
    }
  }
}

void link_on_connected() {
  Link& l = g_link;
  char  t[96];
  LOG_I("comms", "mqtt connected host=%s", l.net.mqtt_host);
  g_broker_seen = true;
  l.away.onConnect();
  topic(t, sizeof t, "cmd/#");
  l.mqtt.subscribe(t, 1);
  l.mqtt.subscribe("homeassistant/status", 1);
  l.mqtt.publish(l.will, 1, true, "online");
  l.force_all  = true;
  l.backoff_ms = 2000;
}

void link_service(uint32_t ms) {
  Link& l = g_link;
  if (!config::net_configured(l.net)) return;

  if (!l.wifi_started) {
    WiFi.mode(WIFI_STA);
    WiFi.setHostname(l.device_id);
    WiFi.setAutoReconnect(true);
    WiFi.begin(l.net.wifi_ssid, l.net.wifi_pass[0] ? l.net.wifi_pass : nullptr);
    l.wifi_started = true;
    LOG_I("comms", "wifi starting ssid=%s", l.net.wifi_ssid);
  }
  if (WiFi.status() != WL_CONNECTED) return;

  if (!l.mqtt.connected() && l.mqtt.disconnected() &&
      static_cast<int32_t>(ms - l.next_try_ms) >= 0) {
    LOG_I("comms", "mqtt connecting host=%s port=%u", l.net.mqtt_host,
          static_cast<unsigned>(l.net.mqtt_port));
    l.mqtt.connect();
    l.next_try_ms = ms + l.backoff_ms;
    l.backoff_ms  = l.backoff_ms < 60000 ? l.backoff_ms * 2 : 60000;
  }
  l.mqtt.loop();  // may block on a TCP connect; logic never waits on it (§7.2)

  if (l.just_connected) {
    l.just_connected = false;
    link_on_connected();
  }
  if (!l.mqtt.connected()) return;

  if (l.force_all) {
    const size_t n = comms::build_discovery(l.device_id, l.fw, g_disc, sizeof g_disc);
    char         t[96];
    snprintf(t, sizeof t, "homeassistant/device/%s/config", l.device_id);
    if (n == 0 || l.mqtt.publish(t, 1, true, reinterpret_cast<const uint8_t*>(g_disc), n) == 0) {
      LOG_E("comms", "discovery publish failed len=%u", static_cast<unsigned>(n));
    }
  }
  MqttResult r;
  while (xQueueReceive(q_result, &r, 0) == pdTRUE) {
    publish_event(r.topic, r.payload, r.len, r.result, r.reason);
  }
  publish_states(ms);
  l.force_all = false;

  // FR-DX2: 1 Hz while diag_raw is on (contract §3.10).
  if (l.diag_raw && static_cast<int32_t>(ms - l.next_diag_ms) >= 0) {
    l.next_diag_ms = ms + 1000;
    static modbus::View v;
    controller::Snapshot s{};
    if (xQueuePeek(q_mb, &v, 0) == pdTRUE && xQueuePeek(q_state, &s, 0) == pdTRUE) {
      const size_t n = comms::build_diag_raw(v, s.mono_s, s.unix_s, g_out, sizeof g_out);
      char         t[96];
      topic(t, sizeof t, "diag/raw");
      if (n > 0) l.mqtt.publish(t, 0, false, reinterpret_cast<const uint8_t*>(g_out), n);
    }
  }
}

// The network page's view (FR-UI1).
void publish_net_view() {
  ui::NetView v{};
  v.configured = config::net_configured(g_link.net);
  v.wifi_up    = WiFi.status() == WL_CONNECTED;
  v.rssi_dbm   = v.wifi_up ? static_cast<int32_t>(WiFi.RSSI()) : INT32_MIN;
  if (v.wifi_up) snprintf(v.ip, sizeof v.ip, "%s", WiFi.localIP().toString().c_str());
  v.mqtt_up = g_link.mqtt.connected();
  snprintf(v.device_id, sizeof v.device_id, "%s", g_link.device_id);
  snprintf(v.fw, sizeof v.fw, "%s", g_link.fw);
  xQueueOverwrite(q_net, &v);
}

void comms_task(void*) {
  // Not on the task watchdog: a TCP connect or DNS lookup may block for seconds, and that
  // must not reboot the controller. logic logs a stall instead.
  g_link.mqtt.onConnect(on_connect);
  g_link.mqtt.onDisconnect(on_disconnect);
  g_link.mqtt.onMessage(on_message);

  char       buf[256];
  size_t     n           = 0;
  uint32_t   next_reload   = 0;
  uint32_t   next_net_view = 0;
  TickType_t last          = xTaskGetTickCount();
  for (;;) {
    const uint32_t ms = millis();
    g_comms_beat      = ms;

    LogLine l;
    while (xQueueReceive(q_log, &l, 0) == pdTRUE) {
      serial_write(l.text, l.len);
      netcon::on_line(l.text, l.len);
    }

    while (Serial.available() > 0) {
      const int ch = Serial.read();
      if (ch < 0) break;
      if (ch == '\n') {
        buf[n] = '\0';
        handle_line(buf, false);
        n = 0;
      } else if (n + 1 < sizeof buf) {
        buf[n++] = static_cast<char>(ch);
      }
    }

    if (static_cast<int32_t>(ms - next_reload) >= 0) {
      next_reload = ms + 2000;
      link_reload();
    }
    link_service(ms);

    // The network console (FR-DX6), independent of the broker.
    if (WiFi.status() == WL_CONNECTED) {
      if (netcon::service(ms, g_link.console_pass, net_line) == netcon::Event::OtaDone) {
        console::Command rb;
        rb.kind = console::Kind::Reboot;  // logic commits what's pending, then restarts
        xQueueSend(q_cmd, &rb, portMAX_DELAY);
      }
    } else {
      netcon::stop();
    }

    if (static_cast<int32_t>(ms - next_net_view) >= 0) {
      next_net_view = ms + 1000;
      publish_net_view();
    }

    vTaskDelayUntil(&last, pdMS_TO_TICKS(50));
  }
}

// --- store --------------------------------------------------------------------------------

void store_task(void*) {
  watchdog_subscribe();
  TickType_t last = xTaskGetTickCount();
  for (;;) {
    xSemaphoreTake(g_model, portMAX_DELAY);
    g_cfg_store.service(millis());
    xSemaphoreGive(g_model);
    watchdog_feed();
    vTaskDelayUntil(&last, pdMS_TO_TICKS(1000));
  }
}

void spawn(TaskFunction_t fn, const char* name, uint32_t stack, UBaseType_t prio, BaseType_t core) {
  if (xTaskCreatePinnedToCore(fn, name, stack, nullptr, prio, nullptr, core) != pdPASS) {
    LOG_E("app", "task create failed name=%s", name);
  }
}

}  // namespace

void begin_log_queue() {
  q_log = xQueueCreate(32, sizeof(LogLine));
  log::set_sink(queued_sink);
}

void start(controller::BootReason reason, int64_t rtc_unix, const char* fw) {
  snprintf(g_link.fw, sizeof g_link.fw, "%s", fw);
  g_model = xSemaphoreCreateMutex();
  q_di    = xQueueCreate(1, sizeof(controller::DiFrame));
  q_out   = xQueueCreate(1, sizeof(interlock::Outputs));
  q_state = xQueueCreate(1, sizeof(controller::Snapshot));
  q_btn   = xQueueCreate(8, sizeof(uint8_t));
  q_panel = xQueueCreate(4, sizeof(PanelAction));
  q_cmd   = xQueueCreate(8, sizeof(console::Command));
  q_sim   = xQueueCreate(8, sizeof(console::Command));
  q_mqtt   = xQueueCreate(8, sizeof(MqttRequest));
  q_result = xQueueCreate(8, sizeof(MqttResult));
  q_health = xQueueCreate(1, sizeof(comms::HealthAlerts));
  q_net    = xQueueCreate(1, sizeof(ui::NetView));
  q_mb     = xQueueCreate(1, sizeof(modbus::View));
  q_mbcmd  = xQueueCreate(2, sizeof(uint32_t));

  const interlock::Outputs off{false, false};
  xQueueOverwrite(q_out, &off);

  g_clock.update(millis());
  int64_t step = 0;
  if (rtc_unix != 0 && g_clock.setWall(rtc_unix, clock::WallSource::Rtc, &step)) {
    LOG_I("app", "wall from rtc unix=%lld", static_cast<long long>(rtc_unix));
  } else {
    LOG_W("app", "wall unknown: rtc unset");
  }

  if (!g_nvs.begin()) LOG_E("app", "nvs open failed: defaults, latches in RAM only");
  const storage::LoadReport rep = g_cfg_store.load(millis());
#if AQUALINK_HAVE_SECRETS
  if (!config::net_configured(g_cfg.net())) {
    config::NetSettings n{};
    snprintf(n.wifi_ssid, sizeof n.wifi_ssid, "%s", AQUALINK_WIFI_SSID);
    snprintf(n.wifi_pass, sizeof n.wifi_pass, "%s", AQUALINK_WIFI_PASSWORD);
    snprintf(n.mqtt_host, sizeof n.mqtt_host, "%s", AQUALINK_MQTT_HOST);
    n.mqtt_port = AQUALINK_MQTT_PORT;
    snprintf(n.mqtt_user, sizeof n.mqtt_user, "%s", AQUALINK_MQTT_USER);
    snprintf(n.mqtt_pass, sizeof n.mqtt_pass, "%s", AQUALINK_MQTT_PASSWORD);
    LOG_I("app", "net seeded from secrets.h ok=%d", g_cfg.setNet(n));
  }
#ifdef AQUALINK_CONSOLE_PASSWORD
  // The template's placeholder would be a known password: never seed it.
  if (g_cfg.consolePass()[0] == '\0' && std::strcmp(AQUALINK_CONSOLE_PASSWORD, "change-me") != 0) {
    LOG_I("app", "console password seeded from secrets.h ok=%d",
          g_cfg.setConsolePass(AQUALINK_CONSOLE_PASSWORD));
  }
#endif
#endif
  g_trial = ota::running_pending();
  LOG_I("app", "slot=%s trial=%d", ota::running_label(), g_trial);
  LOG_I("app", "config %s schema=%u", storage::wire(rep.status),
        static_cast<unsigned>(rep.stored_schema));
  g_ctl.begin(reason, rep, g_clock.now());
  if (AQUALINK_SIM) LOG_W("app", "SIMULATION BUILD: inputs simulated, relays held off");

  spawn(io_task, "io", 4096, 5, 1);
  spawn(logic_task, "logic", 6144, 4, 1);
  spawn(ui_task, "ui", 4096, 3, 0);
  // comms writes USB serial, so it runs on core 1 with the USB interrupt (setup() called
  // Serial.begin() there). In the core's HWCDC, write() flushes the hardware FIFO without a
  // lock; from the other core that flush can land while the interrupt is filling the FIFO,
  // and the rest of that packet is lost. On core 0 a 2 KB burst lost about half its bytes,
  // all accepted by write() (bench, 2026-12-10). io and logic outrank comms on this core.
  spawn(comms_task, "comms", 8192, 2, 1);
  spawn(store_task, "store", 4096, 1, 0);
}

}  // namespace aqualink::app
