// SPDX-License-Identifier: MIT
//
// The five tasks of PRD §7.2. Task FW-06. The header has the layout.

#include "app/tasks.h"

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <cstring>

#include "board/board_stamplc.h"
#include "board/debounce.h"
#include "board/watchdog.h"
#include "config/config.h"
#include "log/log.h"
#include "logic/alerts.h"
#include "logic/sim_plant.h"
#include "service/console_cmd.h"
#include "storage/nvs_backend_esp.h"
#include "storage/nvs_store.h"
#include "ui/confirm.h"

#ifndef AQUALINK_SIM
#define AQUALINK_SIM 0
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
volatile uint32_t g_log_dropped = 0;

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

    // Buttons: on expander A, so read here and passed on.
    const uint8_t pressed = board_poll_buttons();
    if (pressed != 0) xQueueSend(q_btn, &pressed, 0);

    ++pass;
    watchdog_feed();
    vTaskDelayUntil(&last, pdMS_TO_TICKS(1000 / debounce::kIoRateHz));
  }
}

// --- logic --------------------------------------------------------------------------------

void run_command(const console::Command& c, clock::Now now) {
  char msg[96];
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

    g_ctl.tick(di, now);
    const interlock::Outputs   out  = g_ctl.outputs();
    const controller::Snapshot snap = g_ctl.snapshot(now);
    xSemaphoreGive(g_model);

    xQueueOverwrite(q_out, &out);
    xQueueOverwrite(q_state, &snap);
    watchdog_feed();
    vTaskDelayUntil(&last, pdMS_TO_TICKS(500));
  }
}

// --- ui -----------------------------------------------------------------------------------

void ui_task(void*) {
  watchdog_subscribe();
  ui::ConfirmGuard     guard;
  controller::Snapshot snap{};
  bool                 have = false;
  char                 lines[5][24]  = {};
  char                 shown[5][24]  = {};
  bool                 drawn_once    = false;
  TickType_t           last          = xTaskGetTickCount();

  for (;;) {
    if (xQueuePeek(q_state, &snap, 0) == pdTRUE) have = true;
    const uint32_t ms = millis();

    uint8_t bits = 0;
    while (xQueueReceive(q_btn, &bits, 0) == pdTRUE) {
      static constexpr ui::Button kOrder[] = {ui::Button::A, ui::Button::B, ui::Button::C};
      for (int i = 0; i < 3; ++i) {
        if (!(bits & (1u << i))) continue;
        const ui::Action a = guard.press(kOrder[i], ms, have && snap.shutdown_held,
                                         have && snap.any_latch);
        PanelAction pa;
        bool        send = true;
        switch (a) {
          case ui::Action::ClearLatches: pa = PanelAction::Clear;    break;
          case ui::Action::Shutdown:     pa = PanelAction::Shutdown; break;
          case ui::Action::Enable:       pa = PanelAction::Enable;   break;
          case ui::Action::None:         send = false;               break;
        }
        if (send) xQueueSend(q_panel, &pa, 0);
      }
    }
    guard.poll(ms);

    // FW-08 builds the pages; this is one status page.
    snprintf(lines[0], sizeof lines[0], "%s %s", AQUALINK_SIM ? "AquaLink SIM" : "AquaLink",
             have ? alerts::wire(snap.rollup) : "");
    if (have) {
      snprintf(lines[1], sizeof lines[1], "UV %s%s", interlock::wire(snap.uv.state),
               snap.uv.fault_latched || snap.uv.sense_fault_latched ? " LATCH" : "");
      snprintf(lines[2], sizeof lines[2], "Valve %s%s", interlock::wire(snap.valve.state),
               snap.valve.circuit_fault_latched || snap.valve.branch_fault_latched ? " LATCH"
                                                                                   : "");
      snprintf(lines[3], sizeof lines[3], "%s %s", config::wire(snap.control_mode),
               snap.shutdown_held ? "SHUTDOWN" : "");
    }
    snprintf(lines[4], sizeof lines[4], "%s", ui::prompt(guard.armed()));
    for (size_t r = 0; r < 5; ++r) {
      if (!drawn_once || std::strcmp(lines[r], shown[r]) != 0) {
        board_show_line(r, lines[r]);
        std::memcpy(shown[r], lines[r], sizeof shown[r]);
      }
    }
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

void handle_line(const char* line) {
  const console::Command c = console::parse(line);
  switch (c.kind) {
    case console::Kind::None:
      return;
    case console::Kind::Unknown:
      reply("unknown command; try help");
      return;
    case console::Kind::Help:
      reply("status | reboot | uv on|off|auto | valve open|closed|auto");
      reply("lamp replaced | ack <id> | ack all | control manual|auto confirm");
      if (AQUALINK_SIM) {
        reply("sim lamp good|bad | sim fuse ok|blown | sim wire ok|cut | sim nc ok|open");
        reply("sim pump on|off | sim mains on|off");
      }
      reply("Latched faults clear only at the panel: C, then C again within 5 s");
      return;
    case console::Kind::Status:
      print_status();
      return;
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

void comms_task(void*) {
  watchdog_subscribe();
  char       buf[80];
  size_t     n    = 0;
  TickType_t last = xTaskGetTickCount();
  for (;;) {
    LogLine l;
    while (xQueueReceive(q_log, &l, 0) == pdTRUE) serial_write(l.text, l.len);

    while (Serial.available() > 0) {
      const int ch = Serial.read();
      if (ch < 0) break;
      if (ch == '\n') {
        buf[n] = '\0';
        handle_line(buf);
        n = 0;
      } else if (n + 1 < sizeof buf) {
        buf[n++] = static_cast<char>(ch);
      }
    }

    watchdog_feed();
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

void start(controller::BootReason reason, int64_t rtc_unix) {
  g_model = xSemaphoreCreateMutex();
  q_di    = xQueueCreate(1, sizeof(controller::DiFrame));
  q_out   = xQueueCreate(1, sizeof(interlock::Outputs));
  q_state = xQueueCreate(1, sizeof(controller::Snapshot));
  q_btn   = xQueueCreate(8, sizeof(uint8_t));
  q_panel = xQueueCreate(4, sizeof(PanelAction));
  q_cmd   = xQueueCreate(8, sizeof(console::Command));
  q_sim   = xQueueCreate(8, sizeof(console::Command));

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
  LOG_I("app", "config %s schema=%u", storage::wire(rep.status),
        static_cast<unsigned>(rep.stored_schema));
  g_ctl.begin(reason, rep, g_clock.now());
  if (AQUALINK_SIM) LOG_W("app", "SIMULATION BUILD: inputs simulated, relays held off");

  spawn(io_task, "io", 4096, 5, 1);
  spawn(logic_task, "logic", 6144, 4, 1);
  spawn(ui_task, "ui", 4096, 3, 0);
  spawn(comms_task, "comms", 6144, 2, 0);
  spawn(store_task, "store", 4096, 1, 0);
}

}  // namespace aqualink::app
