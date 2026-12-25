// SPDX-License-Identifier: MIT
//
// The five tasks of PRD §7.2. Tasks FW-06, FW-07, FW-08, FW-10 and FW-19. The header has the layout.

#include "app/tasks.h"

#include <Arduino.h>
#include <WiFi.h>
#include <espMqttClient.h>
#include <esp_heap_caps.h>
#include <esp_sntp.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <ctime>

#include "app/panel_canvas.h"
#include "app/warm_boot.h"
#include "board/board_stamplc.h"
#include "board/debounce.h"
#include "board/rs485_esp.h"
#include "board/watchdog.h"
#include "comms/away.h"
#include "comms/commands.h"
#include "comms/discovery.h"
#include "comms/discovery_run.h"
#include "comms/droplet.h"
#include "comms/modbus.h"
#include "comms/payloads.h"
#include "comms/publish_gate.h"
#include "config/config.h"
#include "log/log.h"
#include "logic/alerts.h"
#include "logic/journal.h"
#include "logic/sim_plant.h"
#include "logic/spare_io.h"
#include "service/console.h"
#include "service/console_cmd.h"
#include "service/ota_esp.h"
#include "service/trial_boot.h"
#include "storage/flash_region_esp.h"
#include "storage/flashlog.h"
#include "storage/nvs_backend_esp.h"
#include "storage/nvs_store.h"
#include "ui/buttons.h"
#include "ui/display.h"
#include "ui/paint.h"

#ifndef AQUALINK_SIM
#define AQUALINK_SIM 0
#endif

// env:stamplc_bench only (BN-08).
#ifdef AQUALINK_BENCH
#include "bench/bench.h"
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

// SNTP over the LAN's internet access; with none, the RTC carries the time (§7.4).
constexpr const char* kNtp1 = "pool.ntp.org";
constexpr const char* kNtp2 = "time.cloudflare.com";

// --- shared model, under g_model ----------------------------------------------------------
storage::EspNvsBackend g_nvs;
config::Config         g_cfg;
storage::ConfigStore   g_cfg_store(g_nvs, g_cfg);
alerts::AlertRegistry  g_alerts;
controller::Controller g_ctl(g_cfg, g_nvs, g_alerts);
clock::Clock           g_clock;  // logic task only, after start()
SemaphoreHandle_t      g_model = nullptr;

// --- queues -------------------------------------------------------------------------------
// What the ui task's confirmed press asks for. `shown_seq` goes with a clear: the alerts its screen
// could name.
struct PanelMsg {
  ui::Action action;
  uint32_t   shown_seq;
};

struct LogLine {
  uint8_t len;
  char    text[log::kMaxLine];
};

QueueHandle_t q_di     = nullptr;  // controller::DiFrame, mailbox
QueueHandle_t q_out    = nullptr;  // controller::Drive, mailbox
QueueHandle_t q_state  = nullptr;  // controller::Snapshot, mailbox
QueueHandle_t q_btn    = nullptr;  // uint8_t button bits
QueueHandle_t q_panel  = nullptr;  // PanelMsg, written by ui only
QueueHandle_t q_refused = nullptr;  // const char*, mailbox, logic -> ui: static reason text
QueueHandle_t q_light  = nullptr;  // uint8_t color bits, mailbox, ui -> io
QueueHandle_t q_cmd    = nullptr;  // console::Command
QueueHandle_t q_sim    = nullptr;  // console::Command (Kind::Sim)
QueueHandle_t q_log    = nullptr;  // LogLine
QueueHandle_t q_mqtt   = nullptr;  // MqttRequest, comms -> logic
QueueHandle_t q_config = nullptr;  // ConfigRequest, comms -> logic
QueueHandle_t q_result = nullptr;  // MqttResult, logic -> comms
QueueHandle_t q_health = nullptr;  // comms::HealthAlerts, mailbox
QueueHandle_t q_net    = nullptr;  // ui::NetView, mailbox, comms -> ui
QueueHandle_t q_mb     = nullptr;  // modbus::View, mailbox, io -> comms
QueueHandle_t q_frame  = nullptr;  // analog::Frame, io -> logic
QueueHandle_t q_droplet = nullptr;  // droplet::Message, comms -> logic
QueueHandle_t q_board  = nullptr;  // power::Board, mailbox, io -> logic
QueueHandle_t q_mbcmd  = nullptr;  // uint32_t commissioning baud, comms -> io
QueueHandle_t q_event  = nullptr;  // storage::Event, any task -> store
QueueHandle_t q_flog   = nullptr;  // LogLine, any task -> store, for the log ring
QueueHandle_t q_store  = nullptr;  // StoreRequest, comms -> store
QueueHandle_t q_outage = nullptr;  // OutageReply, store -> comms
QueueHandle_t q_dump   = nullptr;  // DumpLine, store -> comms
QueueHandle_t q_rtc    = nullptr;  // int64_t unix seconds, mailbox, logic -> io
std::atomic<uint32_t> g_event_dropped{0};  // q_event was full: a gap the ring can't show
std::atomic<uint32_t> g_flog_dropped{0};
std::atomic<uint32_t> g_frame_dropped{0};
std::atomic<uint32_t> g_droplet_link{0};     // droplet::Monitor::link(); comms counts it up
std::atomic<bool>     g_board_wanted{false};  // `mains` measures: io reads the LM75 and INA226
std::atomic<bool>     g_away{false};         // effective away (FR-HA2), comms -> logic
std::atomic<bool>     g_ntp_synced{false};   // SNTP set the system clock; logic takes it
std::atomic<bool>     g_dump_cancel{false};  // the session that asked has gone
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
struct ConfigRequest {  // `cmd/config`, on its own queue because it's large
  MqttRequest      rq;
  comms::ConfigSet set;
};
struct MqttResult {
  char    topic[16];
  uint8_t payload[64];
  uint8_t len;
  char    result[10];
  char    reason[48];
};

struct StoreRequest {
  enum class What : uint8_t {
    Outage, ShowEvents, ShowLog, Status, CaptureList, CaptureGet, CaptureDelete
  } what;
  uint32_t arg;  // Outage: the link's generation; Show: entries, 0 = all; Capture: its id, 0 = all
};
struct OutageReply {
  uint32_t               link_gen;
  storage::OutageSummary summary;
};
struct DumpLine {
  uint8_t len;  // 0: the dump is done
  char    text[storage::FlashLog::kMaxOut];
};

// Never blocks. Any task, and setup() before the tasks start.
void post_event(const storage::Event& e) {
  if (q_event == nullptr || xQueueSend(q_event, &e, 0) != pdTRUE) ++g_event_dropped;
}

journal::Journal g_journal(post_event);  // logic task only, after start()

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
  // Its own queue, so the log ring keeps filling while comms is stuck on the network.
  if (storage::line_kept(l.text, l.len) && xQueueSend(q_flog, &l, 0) != pdTRUE) ++g_flog_dropped;
}

// Console replies bypass the level filter.
void reply(const char* text) {
  char line[log::kMaxLine];
  int  n = snprintf(line, sizeof line, "> %s\n", text);
  if (n > 0) queued_sink(line, static_cast<size_t>(n) < sizeof line ? n : sizeof line - 1);
}

// io only. Never blocks.
void post_frame(const analog::Frame& f) {
  if (xQueueSend(q_frame, &f, 0) == pdTRUE) return;
  analog::Frame oldest;
  xQueueReceive(q_frame, &oldest, 0);
  xQueueSend(q_frame, &f, 0);
  ++g_frame_dropped;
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
  uint32_t seen_ok = 0;

  debounce::Debouncer di;
  sim::Plant          plant;
  controller::Drive   asked;  // q_out has start()'s before the first pass
  interlock::HoldGuard guard;
  bool                guard_logged = false;
  controller::Drive   written;
  uint32_t            pass         = 0;
  uint32_t            write_errors = 0;
  uint32_t            board_ms     = 0;
  bool                board_read   = false;  // since `mains` last began to measure
  bool                first        = true;
  TickType_t          last         = xTaskGetTickCount();

  for (;;) {
    xQueuePeek(q_out, &asked, 0);
    // FR-UV9: however long logic takes, Relay 1 stays on past UV for 10 s at most.
    controller::Drive want = asked;
    want.safety            = guard.limit(asked.safety, millis());
    if (guard.tripped() && !guard_logged) LOG_E("io", "valve relay cut: UV off at the test limit");
    guard_logged = guard.tripped();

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
          case console::SimKnob::Contact: plant.contact_stuck = !v; break;
        }
      }
      raw = plant.inputs(want.safety, millis() / 1000);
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
    // waits behind the AC write. K2-K4 share K1's
    // register, whose K1 bit comes only from the interlock. A sim build holds all off (FR-DX1).
    const controller::Drive drive = AQUALINK_SIM ? controller::Drive{} : want;
    const bool changed = first || drive.safety.valve_relay != written.safety.valve_relay ||
                         drive.safety.uv_power != written.safety.uv_power ||
                         drive.spares != written.spares;
    if (changed || pass % debounce::kIoRateHz == 0) {
      const bool v_ok =
          board_write_relays(spare::dc_mask(drive.safety.valve_relay, drive.spares));
      const bool a_ok = board_write_ac_relay(drive.safety.uv_power);
      if (v_ok && a_ok) {
        if (changed) {
          LOG_I("io", "relays valve=%d uv=%d spares=0x%02x", drive.safety.valve_relay,
                drive.safety.uv_power, drive.spares);
        }
        written = drive;
        first   = false;
      } else if (write_errors++ % 25 == 0) {
        LOG_E("io", "relay write failed valve=%d ac=%d count=%u", v_ok, a_ok,
              static_cast<unsigned>(write_errors));
      }
    }
    // What the relays have, not what's asked: a close that can't be written leaves it running.
    warm_boot::test_backstop(written.safety.valve_relay && !written.safety.uv_power);

    // Modbus: never waits; see comms/modbus.h.
    uint32_t from_baud = 0;
    if (xQueueReceive(q_mbcmd, &from_baud, 0) == pdTRUE && !mb.startCommission(from_baud)) {
      LOG_W("modbus", "commission refused baud=%u", static_cast<unsigned>(from_baud));
    }
    mb.tick(millis());
    xQueueOverwrite(q_mb, &mb.view());
    analog::Frame af;
    if (analog::next_frame(mb.view(), &seen_ok, &af)) post_frame(af);

    // The LM75 and the INA226 for `state/power` (FR-PW7), after the relays. Not in the interlock test: a
    // slow bus would eat into HoldGuard's margin.
    if (!g_board_wanted) {
      board_read = false;
    } else if (written.safety.valve_relay && !written.safety.uv_power) {
      // wait
    } else if (!board_read || millis() - board_ms >= power::kBoardReadMs) {
      board_read           = true;
      board_ms             = millis();
      const BoardSensors s = board_read_sensors();
      power::Board       b;
      if (s.temp_c10 != INT16_MIN) b.enclosure_c = static_cast<float>(s.temp_c10) / 10.0f;
      if (s.bus_mv != UINT16_MAX) b.vin_v = static_cast<float>(s.bus_mv) / 1000.0f;
      xQueueOverwrite(q_board, &b);
    }

    // NTP's time into the RTC, for the next boot without a network (§7.4).
    int64_t rtc_unix = 0;
    if (xQueueReceive(q_rtc, &rtc_unix, 0) == pdTRUE) {
      const time_t t = static_cast<time_t>(rtc_unix);
      std::tm      tm{};
      gmtime_r(&t, &tm);
      if (!board_rtc_set(tm)) LOG_E("io", "rtc set failed");
    }

    // Buttons: on expander A, so read here and passed on.
    const uint8_t pressed = board_poll_buttons();
    if (pressed != 0) xQueueSend(q_btn, &pressed, 0);
    // The status light is on the same expander. On a change only.
    uint8_t light = 0;
    if (xQueueReceive(q_light, &light, 0) == pdTRUE) {
      board_set_status_light((light & 1) != 0, (light & 2) != 0, (light & 4) != 0);
    }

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

// Every command that reached logic goes to the event ring with its result (FR-A2).
void note_command(const char* from, const char* what, const char* result, const char* reason,
                  clock::Now now) {
  post_event(storage::make_event(storage::EventKind::Command, now, "%s %s: %s%s%s", from, what,
                                 result, reason[0] ? " " : "", reason));
}

void note_setting(const char* what, bool ok, clock::Now now) {
  if (ok) post_event(storage::make_event(storage::EventKind::Setting, now, "%s changed", what));
}

const char* name(interlock::UvCmd c) {
  return c == interlock::UvCmd::On ? "uv on" : c == interlock::UvCmd::Off ? "uv off" : "uv auto";
}
const char* name(interlock::ValveCmd c) {
  return c == interlock::ValveCmd::OpenRequest ? "valve open"
         : c == interlock::ValveCmd::Closed    ? "valve closed"
                                               : "valve auto";
}

const char* name(interlock::SystemCmd c) {
  return c == interlock::SystemCmd::On ? "system on" : "system off";
}

// FR-A8: the settings the next warm reset will use.
void reply_reset() {
  char msg[80];
  snprintf(msg, sizeof msg, "reset uv=%s valve=%s, used at the next reset",
           config::wire(g_cfg.uvReset()), config::wire(g_cfg.valveReset()));
  reply(msg);
}

void reply_features() {
  for (size_t i = 0; i < config::kFeatureCount; ++i) {
    const auto f = static_cast<config::Feature>(i);
    char       msg[48];
    snprintf(msg, sizeof msg, "feature %s=%s", config::wire(f), config::wire(g_cfg.feature(f)));
    reply(msg);
  }
}

// FR-A9, FR-DI4.
void reply_spares() {
  for (size_t i = 0; i < config::kSpareCount; ++i) {
    const auto s = static_cast<config::Spare>(i);
    char       msg[48];
    snprintf(msg, sizeof msg, "spare %s=%s", config::wire(s),
             g_cfg.spareEnabled(s) ? "enabled" : "disabled");
    reply(msg);
  }
}

// FR-C8: each info alert's setting, and what the features make of it now.
void reply_alerts() {
  for (size_t i = 0; i < alerts::kAlertCount; ++i) {
    const auto id = static_cast<alerts::AlertId>(i);
    if (alerts::info(id).cls == alerts::AlertClass::Safety) continue;
    char msg[96];
    snprintf(msg, sizeof msg, "alert %s setting=%s now=%s", alerts::info(id).wire_id,
             config::wire(g_cfg.alertNotify(id)),
             g_alerts.suppressed(id) ? "off" : g_alerts.logOnly(id) ? "log_only" : "notify");
    reply(msg);
  }
}

void run_command(const console::Command& c, clock::Now now) {
  char msg[160];
  bool ok = false;
  switch (c.kind) {
    case console::Kind::System: {
      const auto r = g_ctl.systemCommand(static_cast<interlock::SystemCmd>(c.arg), now);
      snprintf(msg, sizeof msg, "system %s %s", interlock::wire(r.result), r.reason);
      note_command("console", name(static_cast<interlock::SystemCmd>(c.arg)),
                   interlock::wire(r.result), r.reason, now);
      reply(msg);
      break;
    }
    case console::Kind::Uv: {
      const auto r = g_ctl.uvCommand(static_cast<interlock::UvCmd>(c.arg), now);
      snprintf(msg, sizeof msg, "uv %s %s", interlock::wire(r.result), r.reason);
      note_command("console", name(static_cast<interlock::UvCmd>(c.arg)),
                   interlock::wire(r.result), r.reason, now);
      reply(msg);
      break;
    }
    case console::Kind::Valve: {
      const auto r = g_ctl.valveCommand(static_cast<interlock::ValveCmd>(c.arg), now);
      snprintf(msg, sizeof msg, "valve %s %s", interlock::wire(r.result), r.reason);
      note_command("console", name(static_cast<interlock::ValveCmd>(c.arg)),
                   interlock::wire(r.result), r.reason, now);
      reply(msg);
      break;
    }
    case console::Kind::LampReplaced:
      reply(g_ctl.lampReplaced(now) ? "lamp replaced, saved" : "lamp replaced, save failed");
      note_command("console", "lamp_replaced", "accepted", "", now);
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
    case console::Kind::ResetUv:
      g_ctl.setUvReset(static_cast<config::UvReset>(c.arg));
      note_setting("uv_reset", true, now);
      reply_reset();
      break;
    case console::Kind::ResetValve:
      g_ctl.setValveReset(static_cast<config::ValveReset>(c.arg));
      note_setting("valve_reset", true, now);
      reply_reset();
      break;
    case console::Kind::ResetShow:
      reply_reset();
      break;
    case console::Kind::FeatureSet: {
      const auto m = static_cast<config::FeatureMode>(c.arg);
      g_ctl.setFeature(c.feature, m, now);
      snprintf(msg, sizeof msg, "feature %s=%s", config::wire(c.feature), config::wire(m));
      post_event(storage::make_event(storage::EventKind::Setting, now, "%s", msg));
      reply(msg);
      break;
    }
    case console::Kind::FeatureShow:
      reply_features();
      break;
    case console::Kind::SpareSet: {
      g_ctl.setSpareEnabled(c.spare, c.arg != 0);
      snprintf(msg, sizeof msg, "spare %s=%s", config::wire(c.spare),
               c.arg != 0 ? "enabled" : "disabled");
      post_event(storage::make_event(storage::EventKind::Setting, now, "%s", msg));
      reply(msg);
      break;
    }
    case console::Kind::SpareShow:
      reply_spares();
      break;
    case console::Kind::AlertSet: {
      const auto n = static_cast<config::AlertNotify>(c.arg);
      ok           = g_ctl.setAlertNotify(c.alert, n, now);
      snprintf(msg, sizeof msg, "alert %s=%s", alerts::info(c.alert).wire_id, config::wire(n));
      if (ok) post_event(storage::make_event(storage::EventKind::Setting, now, "%s", msg));
      reply(ok ? msg : "rejected: a safety alert always notifies");
      break;
    }
    case console::Kind::AlertShow:
      reply_alerts();
      break;
    case console::Kind::DataReset:
      // Saved at once, so the reply is true. Latches, settings and the rings are untouched.
      ok = g_ctl.benchDataReset(now);
      ok = g_cfg_store.flush(static_cast<uint32_t>(g_clock.monoMs())) && ok;
      reply(ok ? "bench data reset, saved" : "bench data reset, save failed");
      post_event(storage::make_event(storage::EventKind::Setting, now, "bench data reset"));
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
      ok = g_cfg.setNet(n);
      reply(ok ? "net saved; reconnecting" : "rejected: invalid value");
      note_setting(c.kind == console::Kind::NetWifi ? "wifi" : "mqtt", ok, now);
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
      ok = g_cfg.setDeviceId(c.s1);
      reply(ok ? "device id saved; reconnecting" : "rejected: invalid value");
      note_setting("device_id", ok, now);
      break;
    case console::Kind::DropletPrefix:
      // Comms reloads it within 2 s and moves its subscription.
      ok = g_cfg.setDropletPrefix(c.s1);
      reply(ok ? "droplet prefix saved; in use within 2 s" : "rejected: invalid value");
      note_setting("droplet_prefix", ok, now);
      break;
    case console::Kind::PumpGain:
      ok = g_cfg.setCtGain(c.value);
      reply(ok ? "pump gain saved; the cycle in progress is dropped" : "rejected: invalid value");
      note_setting("pump_gain", ok, now);
      break;
    case console::Kind::CaptureStart: {
      const auto r = g_ctl.captureStart(c.size, now);
      const capture::View v = g_ctl.captureView();
      if (r.result == interlock::Result::Accepted) {
        snprintf(msg, sizeof msg, "capture %u started, %u s", static_cast<unsigned>(v.id),
                 static_cast<unsigned>(v.window_s));
      } else if (std::strcmp(r.reason, "full") == 0) {
        snprintf(msg, sizeof msg, "rejected: full, %u s fit. Delete a capture",
                 static_cast<unsigned>(g_ctl.capturePipe().roomS()));
      } else {
        snprintf(msg, sizeof msg, "rejected: %s", std::strcmp(r.reason, "busy") == 0
                                                      ? "busy, one is running or being saved"
                                                      : "disabled, pressure, pump and temperature are off");
      }
      note_command("console", "capture start", interlock::wire(r.result), r.reason, now);
      reply(msg);
      break;
    }
    case console::Kind::CaptureStop:
      reply(g_ctl.captureStop() ? "capture stopped; capture list shows it once saved" : "none running");
      break;
    case console::Kind::CommissionStart:
    case console::Kind::CommissionShow: {
      const auto  h    = static_cast<commission::Hook>(c.arg);
      const char* name = commission::wire(h);
      char        line[120];
      if (c.kind == console::Kind::CommissionStart) {
        const auto r = g_ctl.commissionStart(h, now);
        snprintf(line, sizeof line, "commission %s start", name);
        note_command("console", line, interlock::wire(r.result), r.reason, now);
        if (r.result != interlock::Result::Accepted) {
          snprintf(msg, sizeof msg, "%s rejected: its feature is off", line);
          reply(msg);
          break;
        }
      }
      for (size_t i = 0; g_ctl.commissionShow(h, i, line, sizeof line); ++i) {
        snprintf(msg, sizeof msg, "%s: %s", name, line);
        reply(msg);
        // The figure itself, for the record.
        if (i == 0 && c.kind == console::Kind::CommissionShow) {
          post_event(storage::make_event(storage::EventKind::Command, now, "commission %s", msg));
        }
      }
      break;
    }
    case console::Kind::ConsolePass:
      ok = g_cfg.setConsolePass(c.s1);
      reply(ok ? "console password saved" : "rejected: invalid value");
      note_setting("console_password", ok, now);
      break;
    case console::Kind::CalSet:
      ok = g_cfg.setCalibration(c.arg, c.cal);
      reply(ok ? "calibration saved" : "rejected: invalid value");
      note_setting(c.arg == 0 ? "cal_p1" : "cal_p2", ok, now);
      break;
    case console::Kind::CalClear: {
      const config::ChannelCal none{};
      ok = g_cfg.setCalibration(c.arg, none);
      reply(ok ? "calibration cleared" : "rejected");
      note_setting(c.arg == 0 ? "cal_p1" : "cal_p2", ok, now);
      break;
    }
    case console::Kind::TempCalSet:
    case console::Kind::TempCalClear: {
      const bool set = c.kind == console::Kind::TempCalSet;
      ok = g_cfg.setProbeCal(c.arg, set ? c.probe : config::ProbeCal{});
      reply(!ok ? "rejected: invalid value" : set ? "calibration saved" : "calibration cleared");
      snprintf(msg, sizeof msg, "cal_%s",
               temperature::wire(static_cast<temperature::Probe>(c.arg)));
      note_setting(msg, ok, now);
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
      for (size_t i = 0; i < config::kProbeCals; ++i) {
        const config::ProbeCal cal = g_cfg.probeCal(i);
        snprintf(msg, sizeof msg, "%s r1=%.0f r2=%.0f offset=%.2f%s",
                 temperature::wire(static_cast<temperature::Probe>(i)),
                 static_cast<double>(cal.r1), static_cast<double>(cal.r2),
                 static_cast<double>(cal.offset_f),
                 g_cfg.probeCalibrated(i) ? "" : " uncalibrated");
        reply(msg);
      }
      break;
    case console::Kind::Reboot: {
      // The logic task restarts once the valve's minimum open time has passed (FR-V10), or the
      // interlock test has ended.
      const uint32_t wait = g_ctl.requestRestart(now);
      if (wait == 0) {
        reply("rebooting");
      } else {
        snprintf(msg, sizeof msg, "reboot deferred %s: in %u s",
                 g_ctl.interlock().testing() ? "interlock_test" : "valve_min_open",
                 static_cast<unsigned>(wait));
        reply(msg);
      }
      break;
    }
    default:
      break;
  }
}

// Commits what's pending, then gives comms and store time to drain their queues. The caller
// restarts. Logic task, without g_model.
void prepare_restart(const char* why, clock::Now now) {
  xSemaphoreTake(g_model, portMAX_DELAY);
  g_ctl.flush(now);
  g_cfg_store.flush(static_cast<uint32_t>(g_clock.monoMs()));
  xSemaphoreGive(g_model);
  post_event(storage::make_event(storage::EventKind::Reboot, now, "%s", why));
  vTaskDelay(pdMS_TO_TICKS(500));
}

// §4.7's cross-key rules and step 7, and the effect, for a command that passed validation in
// comms. `set` is for Action::Config only.
void run_mqtt(const MqttRequest& rq, const comms::ConfigSet* set, clock::Now now) {
  MqttResult r{};
  std::memcpy(r.topic, rq.topic, sizeof r.topic);
  std::memcpy(r.payload, rq.payload, rq.len);
  r.len = rq.len;
  const char* result = "accepted";
  const char* reason = "";
  switch (rq.in.action) {
    case comms::Action::System: {
      const auto cr = g_ctl.systemCommand(static_cast<interlock::SystemCmd>(rq.in.arg), now);
      result        = interlock::wire(cr.result);
      reason        = cr.reason;
      break;
    }
    case comms::Action::Setting: {
      const auto cr = g_ctl.settingCommand(rq.in.setting, now);
      result        = interlock::wire(cr.result);
      reason        = cr.reason;
      break;
    }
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
    case comms::Action::SpareRelay: {
      const auto cr = g_ctl.spareCommand(rq.in.spare, rq.in.arg != 0);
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
    case comms::Action::Hydrant: {
      const auto cr = g_ctl.hydrantCommand(rq.in.arg != 0, now);
      result        = interlock::wire(cr.result);
      reason        = cr.reason;
      break;
    }
    case comms::Action::FilterReplaced: {
      const auto cr = g_ctl.filterReplaced(now);
      result        = interlock::wire(cr.result);
      reason        = cr.reason;
      break;
    }
    case comms::Action::ResetBaseline: {
      const auto cr = g_ctl.resetBaseline(static_cast<controller::Baseline>(rq.in.arg), now);
      result        = interlock::wire(cr.result);
      reason        = cr.reason;
      break;
    }
    case comms::Action::Config: {
      if (set == nullptr) break;
      const auto cr = g_ctl.configCommand(set->changes, set->n);
      result        = interlock::wire(cr.result);
      reason        = cr.reason;
      break;
    }
    default:
      result = "rejected";
      reason = "unknown_value";
      break;
  }
  std::snprintf(r.result, sizeof r.result, "%s", result);
  std::snprintf(r.reason, sizeof r.reason, "%s", reason);
  LOG_I("logic", "mqtt %s -> %s %s", rq.topic, r.result, r.reason);
  char what[96];
  snprintf(what, sizeof what, "%s %.*s", rq.topic, static_cast<int>(rq.len),
           reinterpret_cast<const char*>(rq.payload));
  note_command("mqtt", what, r.result, r.reason, now);
  xQueueSend(q_result, &r, 0);
}

// SNTP has set the system clock: anchor the wall clock to it and pass it to the RTC.
void take_ntp() {
  const int64_t unix_s = time(nullptr);
  const bool    known  = g_clock.wallKnown();
  int64_t       step   = 0;
  if (!g_clock.setWall(unix_s, clock::WallSource::Ntp, &step)) return;
  xQueueOverwrite(q_rtc, &unix_s);
  // A second either way is rounding, every hour.
  if (known && step >= -1 && step <= 1) return;
  LOG_I("logic", "wall from ntp step_s=%lld known=%d", static_cast<long long>(step), known);
  post_event(storage::make_event(storage::EventKind::Clock, g_clock.now(), "ntp %s step_s=%lld",
                                 known ? "corrected" : "set", static_cast<long long>(step)));
}

void logic_task(void*) {
  watchdog_subscribe();
  TickType_t last = xTaskGetTickCount();
  for (;;) {
    g_clock.update(millis());
    if (g_ntp_synced.exchange(false)) take_ntp();
    const clock::Now now = g_clock.now();

    controller::DiFrame di{0, 0};
    xQueuePeek(q_di, &di, 0);

    xSemaphoreTake(g_model, portMAX_DELAY);
    PanelMsg pm;
    while (xQueueReceive(q_panel, &pm, 0) == pdTRUE) {
      const interlock::CmdResult r = ui::perform(pm.action, pm.shown_seq, &g_ctl, now);
      LOG_W("logic", "panel %s: %s %s", ui::name(pm.action), interlock::wire(r.result), r.reason);
      post_event(storage::make_event(storage::EventKind::Panel, now, "%s: %s%s%s",
                                     ui::name(pm.action), interlock::wire(r.result),
                                     r.reason[0] ? " " : "", r.reason));
      if (r.result == interlock::Result::Rejected) xQueueOverwrite(q_refused, &r.reason);
    }
    console::Command c;
    while (xQueueReceive(q_cmd, &c, 0) == pdTRUE) run_command(c, now);
    MqttRequest rq;
    while (xQueueReceive(q_mqtt, &rq, 0) == pdTRUE) run_mqtt(rq, nullptr, now);
    static ConfigRequest cr;
    while (xQueueReceive(q_config, &cr, 0) == pdTRUE) run_mqtt(cr.rq, &cr.set, now);

    g_ctl.tick(di, now);
    // FR-A8: until then the record that start-up saved stands, unless a command has changed a mode.
    if (g_ctl.warmRecordDue()) warm_boot::save(g_ctl.warmRecord(now));
    if (g_ctl.validated()) warm_boot::stop_backstop();
    // The relays go out before any feature's work, so its flash writes can't hold up a close.
    const controller::Drive out = g_ctl.drive();
    xQueueOverwrite(q_out, &out);
    // Emptied whatever the feature setting, so a feature switched on starts with current frames.
    analog::Frame af;
    while (xQueueReceive(q_frame, &af, 0) == pdTRUE) g_ctl.analogFrame(af);
    // Emptied whatever the setting, for the same reason.
    g_ctl.dropletLink(g_droplet_link.load());
    droplet::Message dm;
    while (xQueueReceive(q_droplet, &dm, 0) == pdTRUE) g_ctl.dropletMessage(dm, now);
    // A stalled comms task can't tell that it has gone stale: home.
    const uint32_t beat = g_comms_beat;
    g_ctl.setAway(g_away.load() && millis() - beat <= 60000);
    const uint32_t feature_ms = millis();
    g_board_wanted = g_cfg.feature(config::Feature::Mains) != config::FeatureMode::Off;
    power::Board board;
    if (xQueueReceive(q_board, &board, 0) == pdTRUE) g_ctl.boardReading(board, feature_ms);
    g_ctl.featureTick(feature_ms, now);
    const controller::Snapshot snap = g_ctl.snapshot(now);
    const bool     restart   = g_ctl.restartDue(now);
    const uint32_t open_hold = g_ctl.interlock().restartHoldLeft(now);
    g_journal.observe(snap);
    static comms::HealthAlerts health;
    health.count = g_alerts.snapshot(health.recs, comms::kHealthMaxAlerts);
    xSemaphoreGive(g_model);

    xQueueOverwrite(q_state, &snap);
    xQueueOverwrite(q_health, &health);

    if (restart) {
      LOG_I("logic", "restarting");
      prepare_restart("console or ota", now);
      ESP.restart();
    }

    // Trial boot after an OTA (FR-C5): good once the broker is reached, else roll back.
    if (g_trial) {
      switch (trial::decide(true, g_broker_seen, millis())) {
        case trial::Verdict::MarkGood:
          ota::mark_good();
          g_trial = false;
          LOG_I("logic", "ota image marked good slot=%s", ota::running_label());
          break;
        case trial::Verdict::RollBack:
          if (open_hold > 0) break;  // FR-V10: a planned restart too. Asked again next tick
          LOG_E("logic", "ota trial failed: no broker in %u s; rolling back",
                static_cast<unsigned>(trial::kTrialTimeoutMs / 1000));
          prepare_restart("ota rollback: no broker", now);
          ota::roll_back();
          break;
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
    vTaskDelayUntil(&last, pdMS_TO_TICKS(interlock::kTickMs));
  }
}

// --- ui -----------------------------------------------------------------------------------

// The status light's color bits for the banner's color. Gray, off on purpose, is dark.
uint8_t light_bits(ui::Color c) {
  constexpr uint8_t kR = 1, kG = 2;
  switch (c) {
    case ui::Color::Green: return kG;
    case ui::Color::Amber: return kR | kG;
    case ui::Color::Red:   return kR;
    default:               return 0;
  }
}

// FR-UI1 to FR-UI4. Works with the network down: presses go from io to here to logic, and
// nothing on the way waits on comms.
void ui_task(void*) {
  watchdog_subscribe();
  ui::Panel            panel;
  controller::Snapshot snap{};
  bool                 have = false;
  static comms::HealthAlerts health;  // ~1.4 KB: off the stack, as are the screens
  ui::NetView          net{};
  bool                 have_net = false;
  static ui::Screen    screen;
  static ui::Screen    shown;
  bool                 first = true;
  uint8_t              light = 0;
  TickType_t           last  = xTaskGetTickCount();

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
        const PanelMsg pm{panel.press(kOrder[i], ms, have ? &snap : nullptr), panel.shownSeq()};
        if (pm.action != ui::Action::None && xQueueSend(q_panel, &pm, 0) != pdTRUE) {
          LOG_E("ui", "panel action dropped");
        }
      }
    }
    const char* why = nullptr;
    if (xQueueReceive(q_refused, &why, 0) == pdTRUE) panel.refused(why, ms);

    const ui::Beep beep = panel.poll(ms, have ? &snap : nullptr);
    if (beep == ui::Beep::Alarm) board_beep(2000, 300);
    if (beep == ui::Beep::Chirp) board_beep(1000, 80);

    ui::View view;
    view.snap        = have ? &snap : nullptr;
    view.recs        = health.recs;
    view.n_recs      = std::min(health.count, comms::kHealthMaxAlerts);
    view.alert_count = health.count;
    view.net         = have_net ? &net : nullptr;
    view.page        = panel.page();
    view.selected    = panel.selected();
    view.armed       = panel.armed();
    view.remind      = panel.remind();
    view.note        = panel.note();
    view.lock_hint   = panel.lockHint();
    view.sim         = AQUALINK_SIM != 0;
    ui::render(view, &screen);
    ui::paint(screen, &shown, &first, &panel_canvas());
    const uint8_t want = light_bits(ui::banner_color(view));
    if (want != light && xQueueOverwrite(q_light, &want) == pdTRUE) light = want;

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
  const interlock::TestRecord& it = s.system.test;
  snprintf(m, sizeof m, "system on=%d phase=%s phase_s=%ld locked=%d planned=%d test=%s drop_ms=%u latch=%d",
           s.system.on, interlock::wire(s.system.phase), static_cast<long>(s.system.phase_s),
           s.system.locked, s.system.planned,
           it.result == interlock::TestResult::None ? "none" : interlock::wire(it.result),
           static_cast<unsigned>(it.drop_ms),
           s.system.interlock_latched);
  reply(m);
  snprintf(m, sizeof m, "uv mode=%s state=%s power=%d ready=%d pending_s=%ld latch=%d/%d",
           interlock::wire(s.uv.mode), interlock::wire(s.uv.state), s.uv.power, s.uv.ready,
           static_cast<long>(s.uv.pending_s), s.uv.fault_latched, s.uv.sense_fault_latched);
  reply(m);
  snprintf(m, sizeof m, "valve mode=%s state=%s relay=%d closed=%s dwell_s=%ld pending_s=%ld latch=%d/%d",
           interlock::wire(s.valve.mode), interlock::wire(s.valve.state), s.valve.relay,
           interlock::wire(s.valve.closed_reason), static_cast<long>(s.valve.dwell_s),
           static_cast<long>(s.valve.pending_s),
           s.valve.circuit_fault_latched, s.valve.branch_fault_latched);
  reply(m);
  snprintf(m, sizeof m, "lamp h=%u.%u d=%u starts=%u status=%s pump=%d mains=%d",
           static_cast<unsigned>(s.lamp.lamp_h_tenths / 10),
           static_cast<unsigned>(s.lamp.lamp_h_tenths % 10), static_cast<unsigned>(s.lamp.lamp_d),
           static_cast<unsigned>(s.lamp.starts), lamp::wire(s.lamp.status), s.pump_on, s.mains);
  reply(m);
  snprintf(m, sizeof m, "reset uv_reset=%s valve_reset=%s last_boot uv=%s valve=%s reason=%s",
           config::wire(s.reset.uv_reset), config::wire(s.reset.valve_reset),
           warm::wire(s.reset.uv), warm::wire(s.reset.valve), warm::wire(s.reset.reason));
  reply(m);
  int n = snprintf(m, sizeof m, "features");
  for (size_t i = 0; i < config::kFeatureCount; ++i) {
    n += snprintf(m + n, sizeof m - n, " %s=%s", config::wire(static_cast<config::Feature>(i)),
                  config::wire(s.features[i]));
  }
  reply(m);
  n = snprintf(m, sizeof m, "spares on=0x%02x enabled", s.spare_relays);
  for (size_t i = 0; i < config::kSpareCount; ++i) {
    if (!s.spare_enabled[i]) continue;
    n += snprintf(m + n, sizeof m - n, " %s", config::wire(static_cast<config::Spare>(i)));
  }
  reply(m);
  snprintf(m, sizeof m, "control=%s boot=%s di=0x%02x valid=0x%02x uptime_s=%u log_dropped=%u",
           config::wire(s.control_mode), controller::wire(s.boot_reason), s.di_levels,
           s.di_valid, static_cast<unsigned>(s.mono_s), static_cast<unsigned>(g_log_dropped));
  reply(m);
}

// `volts` is what `cal` takes for the reading (FR-C3).
void print_pressure() {
  controller::Snapshot s{};
  if (xQueuePeek(q_state, &s, 0) != pdTRUE) {
    reply("no state yet");
    return;
  }
  const auto mode = s.features[static_cast<size_t>(config::Feature::Pressure)];
  if (mode == config::FeatureMode::Off) {
    reply("pressure feature=off: not measured");
    return;
  }
  const pressure::View& v   = s.pressure;
  const char*           low = pressure::wire(v.low);
  char                  m[log::kMaxLine - 4];
  for (size_t i = 0; i < config::kCalChannels; ++i) {
    const pressure::Channel& c   = v.p[i];
    const unsigned           ch  = static_cast<unsigned>(i + 1);
    const char*              cal = c.calibrated ? "calibrated" : "uncalibrated";
    if (!c.valid) {
      const char* why = pressure::wire(c.fault);
      snprintf(m, sizeof m, "p%u invalid fault=%s %s", ch, why[0] ? why : "no reading yet", cal);
    } else {
      snprintf(m, sizeof m, "p%u volts=%.3f psi=%.2f mean=%.2f min=%.2f max=%.2f slope=%.3f %s",
               ch, static_cast<double>(c.norm_v), static_cast<double>(c.psi),
               static_cast<double>(c.mean), static_cast<double>(c.min),
               static_cast<double>(c.max), static_cast<double>(c.slope), cal);
    }
    reply(m);
  }
  if (v.dp_valid) {
    snprintf(m, sizeof m, "dp=%.2f mean=%.2f", static_cast<double>(v.dp),
             static_cast<double>(v.dp_mean));
    reply(m);
  }
  snprintf(m, sizeof m, "offset=%.3f from %u auto-zeros, %u since boot",
           static_cast<double>(v.dp_offset), static_cast<unsigned>(v.offsets),
           static_cast<unsigned>(v.zero_events));
  reply(m);
  snprintf(m, sizeof m, "rail=%.3f%s stable=%d draw=%d low=%s feature=%s frames_dropped=%u",
           static_cast<double>(v.rail_v), v.rail_valid ? "" : " (none)", v.stable, v.draw,
           low[0] ? low : "unknown", config::wire(mode),
           static_cast<unsigned>(g_frame_dropped.load()));
  reply(m);
}

// What a feature module has, a line at a time (FW-33). `show` is the module's own.
template <typename V>
void print_module(const V& v, bool (*show)(const V&, size_t, char*, size_t)) {
  char m[log::kMaxLine - 4];
  for (size_t i = 0; show(v, i, m, sizeof m); ++i) reply(m);
}

void print_droplet_prefix() {
  char m[24 + config::kDropletPrefixMax];
  xSemaphoreTake(g_model, portMAX_DELAY);
  snprintf(m, sizeof m, "droplet prefix=%s", g_cfg.dropletPrefix());
  xSemaphoreGive(g_model);
  reply(m);
}

void print_pump_gain() {
  char m[32];
  xSemaphoreTake(g_model, portMAX_DELAY);
  snprintf(m, sizeof m, "pump gain=%.4f V/A", static_cast<double>(g_cfg.ctGain()));
  xSemaphoreGive(g_model);
  reply(m);
}

void print_feature(console::Kind k) {
  controller::Snapshot s{};
  if (xQueuePeek(q_state, &s, 0) != pdTRUE) {
    reply("no state yet");
    return;
  }
  auto off = [&s](config::Feature f) {
    if (s.features[static_cast<size_t>(f)] != config::FeatureMode::Off) return false;
    char m[48];
    snprintf(m, sizeof m, "%s feature=off: not measured", config::wire(f));
    reply(m);
    return true;
  };
  switch (k) {
    case console::Kind::DropletShow:
      print_droplet_prefix();
      if (!off(config::Feature::Droplet)) print_module(s.droplet, droplet::show);
      return;
    case console::Kind::PumpShow:
      print_pump_gain();
      if (!off(config::Feature::Pump)) print_module(s.pump, pump::show);
      return;
    case console::Kind::MainsShow:
      if (!off(config::Feature::Mains)) print_module(s.power, power::show);
      return;
    case console::Kind::TemperatureShow:
      if (!off(config::Feature::Temperature)) print_module(s.temperature, temperature::show);
      return;
    case console::Kind::LeaksShow:   print_module(s.leaks, leaks::show);     return;
    case console::Kind::CaptureShow: print_module(s.capture, capture::show); return;
    default: return;
  }
}

// Asks the store task, which owns the rings. It answers through q_dump or the reply queue.
bool ask_store(StoreRequest::What what, uint32_t arg) {
  const StoreRequest rq{what, arg};
  if (xQueueSend(q_store, &rq, 0) == pdTRUE) return true;
  reply("busy");
  return false;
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

// FR-DX7. The same capabilities for all three, so they compare.
comms::Memory read_memory() {
  constexpr uint32_t kCaps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
  return comms::Memory{static_cast<uint32_t>(heap_caps_get_free_size(kCaps)),
                       static_cast<uint32_t>(heap_caps_get_minimum_free_size(kCaps)),
                       static_cast<uint32_t>(heap_caps_get_largest_free_block(kCaps))};
}

// FR-DX7: the heap, and each task's lowest free stack since it started, in bytes. The core is
// built without the FreeRTOS task list, so the system's tasks are looked up by name.
void print_memory() {
  char                m[96];
  const comms::Memory h = read_memory();
  snprintf(m, sizeof m, "heap free=%u min=%u largest=%u", static_cast<unsigned>(h.free_b),
           static_cast<unsigned>(h.min_free_b), static_cast<unsigned>(h.largest_block_b));
  reply(m);
  auto line = [&m](const char* name, TaskHandle_t t) {
    if (t == nullptr) return;
    snprintf(m, sizeof m, "stack %s min_free=%u", name,
             static_cast<unsigned>(uxTaskGetStackHighWaterMark(t)));
    reply(m);
  };
  for (const char* name : {"io", "logic", "ui", "comms", "store", "loopTask", "arduino_events",
                           "sys_evt", "esp_timer", "Tmr Svc", "wifi", "tiT", "ipc0", "ipc1"}) {
    line(name, xTaskGetHandle(name));
  }
  line("idle0", xTaskGetIdleTaskHandleForCPU(0));
  line("idle1", xTaskGetIdleTaskHandleForCPU(1));
}

// Where the running dump goes. Comms only.
enum class DumpTo : uint8_t { None, Serial, Net };
DumpTo g_dump_to = DumpTo::None;

void handle_line(const char* line, bool net) {
#ifdef AQUALINK_BENCH
  if (bench::handle(line, reply)) return;
#endif
  const console::Command c = console::parse(line);
  switch (c.kind) {
    case console::Kind::None:
      return;
    case console::Kind::Unknown:
      reply("unknown command; try help");
      return;
    case console::Kind::Help:
      reply("status | reboot | quit | system on|off");
      reply("uv on|off|auto | valve open|closed|auto");
      reply("lamp replaced | ack <id> | ack all | control manual|auto confirm");
      reply("reset show | reset uv off|hold confirm | reset valve close|reopen|hold confirm");
      reply("feature show | feature <name> off|observe|on confirm");
      reply("  pressure, pump, mains, droplet, temperature");
      reply("spare show | spare <name> enable|disable confirm");
      reply("  relay2, relay3, relay4, input6, input7, input8");
      reply("alert show | alert <id> log_only|notify|default confirm");
      reply("memory show | data reset confirm (bench calibration and lamp record)");
      reply("net show | net wifi <ssid> [<pass>] confirm");
      reply("net mqtt <host> <port> <user> [<pass>] confirm");
      reply("device id <id> confirm | console password <pass> confirm");
      reply("pressure show (its volts are what cal takes)");
      reply("droplet|pump|mains|temperature|leaks|capture show");
      reply("capture start [<s>] | capture stop | capture list | capture get <id>");
      reply("capture delete <id>|all confirm");
      reply("commission pump|drawdown|decay [start confirm]");
      reply("droplet prefix <prefix> confirm | pump gain <V per A> confirm");
      reply("cal show | cal p1|p2 <volts>:<psi> ... confirm | cal p1|p2 clear confirm");
      reply("cal tank|uv_chamber|pipe_air <r1> <r2> [<offset F>]|clear confirm");
      reply("log on|off | log level error|warn|info|debug|trace");
      reply("ota status | ota begin <size> <sig> confirm (scripts/ota_upload.py)");
      reply("modbus show | modbus commission <current baud> confirm");
      reply("events show [<n>|all] | log show [<n>|all] | storage status");
      if (AQUALINK_SIM) {
        reply("sim lamp good|bad | sim fuse ok|blown | sim wire ok|cut | sim nc ok|open");
        reply("sim pump on|off | sim mains on|off | sim contact ok|stuck");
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
    case console::Kind::CaptureList:
      ask_store(StoreRequest::What::CaptureList, 0);
      return;
    case console::Kind::CaptureDelete:
      ask_store(StoreRequest::What::CaptureDelete, c.size);
      return;
    case console::Kind::EventsShow:
    case console::Kind::LogShow:
    case console::Kind::CaptureGet:
      if (g_dump_to != DumpTo::None) {
        reply("busy: a dump is running");
        return;
      }
      g_dump_cancel = false;
      if (ask_store(c.kind == console::Kind::EventsShow ? StoreRequest::What::ShowEvents
                    : c.kind == console::Kind::LogShow  ? StoreRequest::What::ShowLog
                                                        : StoreRequest::What::CaptureGet,
                    c.size)) {
        g_dump_to = net ? DumpTo::Net : DumpTo::Serial;
      }
      return;
    case console::Kind::StorageStatus:
      ask_store(StoreRequest::What::Status, 0);
      return;
    case console::Kind::MemoryShow:
      print_memory();
      return;
    case console::Kind::PressureShow:
      print_pressure();
      return;
    case console::Kind::DropletShow:
    case console::Kind::PumpShow:
    case console::Kind::MainsShow:
    case console::Kind::TemperatureShow:
    case console::Kind::LeaksShow:
    case console::Kind::CaptureShow:
      print_feature(c.kind);
      return;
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
  float                p_deadband    = 0.5f;   // FR-P8
  uint32_t             next_diag_ms  = 0;
  bool                 wifi_started  = false;
  bool                 sntp_started  = false;
  uint32_t             next_try_ms   = 0;
  uint32_t             backoff_ms    = 2000;
  bool                 just_connected = false;
  bool                 up            = false;  // LinkDown posts once per connection
  uint32_t             gen           = 0;      // counts connections
  bool                 outage_due    = false;  // ask store for the outage summary
  uint16_t             outage_packet = 0;      // event/outage waiting for its PUBACK
  bool                 force_all     = false;
  comms::DiscoveryRun  disc;                   // §6.1, §6.1a
  bool                 force_states  = false;  // Discovery is out: HA may have new entities to fill
  config::FeatureMode  disc_features[config::kFeatureCount] = {};  // as Discovery was asked for
  bool                 disc_spares[config::kSpareCount] = {};
  bool                 config_due    = false;  // state/config (§3.8)
  uint32_t             next_config_ms = 0;
  comms::AwayTracker   away;
  comms::TopicGate     gate_system, gate_uv, gate_valve, gate_pump, gate_spare, gate_anomaly, gate_health,
                       gate_power, gate_temperature;
  pressure::PublishGate gate_pressure;
  // Reassembly of a message the client hands over in pieces.
  uint8_t              in_buf[comms::kConfigMaxBytes];
  char                 in_topic[96]  = {};
  size_t               in_total      = 0;
  bool                 in_overflow   = false;
  bool                 droplet_sub   = false;  // subscribed on this connection
  char                 droplet_prefix[config::kDropletPrefixMax + 1] = {};  // the one in use
};
Link g_link;

static_assert(sizeof Link::in_buf >= droplet::kMaxPayload, "on_message passes on what overflows");

char g_out[comms::kLargeStateMaxBytes + 64];
char g_cmp[comms::kLargeStateMaxBytes + 64];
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

// Droplet's `state` or `health`, to logic. A message that can't be queued takes its volume with it, so
// logic starts again as after a reconnect.
void on_droplet(const char* t, const uint8_t* p, size_t len, bool retained) {
  droplet::Message m;
  if (!g_link.droplet_sub || !droplet::parse(g_link.droplet_prefix, t, p, len, retained, &m)) return;
  m.link = g_droplet_link.load();
  m.t_ms = millis();
  if (m.kind == droplet::Kind::Bad) {
    static uint32_t warned_at = 0;  // once a minute at most
    if (warned_at == 0 || m.t_ms - warned_at > 60000) {
      warned_at = m.t_ms;
      LOG_W("comms", "droplet state unreadable len=%u", static_cast<unsigned>(len));
    }
  }
  if (xQueueSend(q_droplet, &m, 0) != pdTRUE) ++g_droplet_link;
}

void handle_message(const char* full_topic, const uint8_t* p, size_t len, bool retained) {
  const size_t base_len = std::strlen(g_link.base);
  if (droplet::is_topic(g_link.droplet_prefix, full_topic)) {
    on_droplet(full_topic, p, len, retained);
    return;
  }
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

  static ConfigRequest cr;  // ~700 bytes: off the stack
  const comms::Inbound in = comms::validate(rel, p, len, retained, &cr.set);
  if (in.action == comms::Action::None) {
    char why[64];
    snprintf(why, sizeof why, "%s%s%s", in.code, in.key[0] ? ": " : "", in.key);
    LOG_W("comms", "rejected %s %s", rel, why);  // FR-A5
    publish_event(rel, p, len, "rejected", why);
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
  bool sent;
  if (in.action == comms::Action::Config) {
    cr.rq = rq;
    sent  = xQueueSend(q_config, &cr, 0) == pdTRUE;
  } else {
    sent = xQueueSend(q_mqtt, &rq, 0) == pdTRUE;
  }
  if (!sent) publish_event(rel, p, len, "rejected", "busy");
}

void on_message(const espMqttClientTypes::MessageProperties& props, const char* t, const uint8_t* p,
                size_t len, size_t index, size_t total) {
  if (total == len && index == 0) {
    handle_message(t, p, len, props.retain);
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
    if (g_link.in_overflow && droplet::is_topic(g_link.droplet_prefix, g_link.in_topic)) {
      on_droplet(g_link.in_topic, nullptr, total, props.retain);  // over kMaxPayload: not read
    } else if (g_link.in_overflow) {
      // Only our own: one from a Droplet prefix just given up can still be on its way.
      const size_t base_len = std::strlen(g_link.base);
      if (std::strncmp(g_link.in_topic, g_link.base, base_len) == 0) {
        publish_event(g_link.in_topic + base_len, p, 0, "rejected", "too_large");
      }
    } else {
      handle_message(g_link.in_topic, g_link.in_buf, total, props.retain);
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

// Both of the Droplet's topics, subscribed or unsubscribed. False if either call failed.
bool droplet_topics(bool subscribe) {
  Link& l = g_link;
  bool  ok = true;
  char  t[sizeof l.droplet_prefix + 8];
  for (const char* leaf : {"state", "health"}) {
    snprintf(t, sizeof t, "%s/%s", l.droplet_prefix, leaf);
    // QoS 0: a repeat would count a volume twice.
    ok = (subscribe ? l.mqtt.subscribe(t, 0) : l.mqtt.unsubscribe(t)) != 0 && ok;
  }
  return ok;
}

// follow_droplet() then subscribes to the new topics. What still comes in on the old ones no longer
// matches, and the new number makes logic start from unknown at once.
void use_droplet_prefix(const char* prefix) {
  Link& l = g_link;
  if (std::strcmp(prefix, l.droplet_prefix) == 0) return;
  if (l.droplet_sub) droplet_topics(false);
  l.droplet_sub = false;
  snprintf(l.droplet_prefix, sizeof l.droplet_prefix, "%s", prefix);
  ++g_droplet_link;
  LOG_I("comms", "droplet prefix=%s", l.droplet_prefix);
}

void link_reload() {
  // The settings can change from the console; take a copy under the model lock.
  config::NetSettings net;
  char                id[sizeof g_link.device_id];
  xSemaphoreTake(g_model, portMAX_DELAY);
  net = g_cfg.net();
  snprintf(id, sizeof id, "%s", g_cfg.deviceId());
  char prefix[sizeof g_link.droplet_prefix];
  snprintf(prefix, sizeof prefix, "%s", g_cfg.dropletPrefix());
  g_link.away_stale_s = g_cfg.u32(config::Key::AwayStaleS);
  g_link.diag_raw     = g_cfg.flag(config::Key::DiagRaw);
  g_link.p_deadband   = g_cfg.real(config::Key::PDeadbandPsi);
  snprintf(g_link.console_pass, sizeof g_link.console_pass, "%s", g_cfg.consolePass());
  xSemaphoreGive(g_model);
  use_droplet_prefix(prefix);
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

// This task's clock reading: monotonic now, and the wall time of logic's last tick.
clock::Now now_seen() {
  controller::Snapshot s{};
  xQueuePeek(q_state, &s, 0);
  return clock::Now{static_cast<uint32_t>(millis() / 1000), s.unix_s};
}

// Once per connection. A failed attempt to reconnect isn't a new outage.
void link_lost(const char* why) {
  if (!g_link.up) return;
  g_link.up            = false;
  g_link.outage_packet = 0;
  post_event(storage::make_event(storage::EventKind::LinkDown, now_seen(), "%s", why));
}

void on_disconnect(espMqttClientTypes::DisconnectReason reason) {
  LOG_W("comms", "mqtt disconnected reason=%u", static_cast<unsigned>(reason));
  link_lost("mqtt");
}

// For Discovery, the next message can go. For the outage summary, the broker has it: the outage is
// closed in the ring. Until then a dropped connection or a reset leaves it open, and the next
// summary covers it too.
void on_publish_ack(uint16_t packet) {
  g_link.disc.acked(packet, millis());
  if (packet == 0 || packet != g_link.outage_packet) return;
  g_link.outage_packet = 0;
  post_event(storage::make_event(storage::EventKind::LinkUp, now_seen(), "mqtt"));
}

void publish_outage(const OutageReply& r) {
  Link& l = g_link;
  if (r.link_gen != l.gen) return;  // from an earlier connection
  if (!r.summary.any) return;
  const size_t n = comms::build_outage(r.summary, now_seen(), g_out, sizeof g_out);
  char         t[96];
  topic(t, sizeof t, "event/outage");
  if (n > 0) l.outage_packet = l.mqtt.publish(t, 1, false, reinterpret_cast<const uint8_t*>(g_out), n);
  LOG_I("comms", "outage duration_s=%lld events=%u boots=%u seq=%u-%u",
        static_cast<long long>(r.summary.duration_s), static_cast<unsigned>(r.summary.events),
        static_cast<unsigned>(r.summary.boots), static_cast<unsigned>(r.summary.first_seq),
        static_cast<unsigned>(r.summary.last_seq));
}

void publish_states(uint32_t ms) {
  Link& l = g_link;
  controller::Snapshot s{};
  if (xQueuePeek(q_state, &s, 0) != pdTRUE) return;
  const bool force = l.force_all || l.force_states;
  char       t[96];

  struct Item {
    comms::TopicGate* gate;
    const char*       rel;
    size_t (*build)(const controller::Snapshot&, char*, size_t, bool);
    bool              active = true;
  };
  auto on = [&s](config::Feature f) {
    return s.features[static_cast<size_t>(f)] != config::FeatureMode::Off;
  };
  const bool pressure_on = on(config::Feature::Pressure);
  // state/system first: HA then has `planned` before the UV or valve change it explains.
  const Item items[] = {{&l.gate_system, "state/system", comms::build_system},
                        {&l.gate_uv, "state/uv", comms::build_uv},
                        {&l.gate_valve, "state/valve", comms::build_valve},
                        {&l.gate_pump, "state/pump", comms::build_pump},
                        {&l.gate_spare, "state/spare", comms::build_spare},
                        {&l.gate_anomaly, "state/anomaly", comms::build_anomaly,
                         pressure_on || on(config::Feature::Droplet)},
                        {&l.gate_power, "state/power", comms::build_power,
                         on(config::Feature::Mains)},
                        {&l.gate_temperature, "state/temperature", comms::build_temperature,
                         on(config::Feature::Temperature)}};
  for (const Item& it : items) {
    if (!it.active) {
      it.gate->reset();
      continue;
    }
    const size_t   nc = it.build(s, g_cmp, sizeof g_cmp, true);
    const uint32_t h  = comms::fnv1a(g_cmp, nc);
    if (!it.gate->due(h, ms, force)) continue;
    const size_t n = it.build(s, g_out, sizeof g_out, false);
    topic(t, sizeof t, it.rel);
    if (n > 0 && l.mqtt.publish(t, 0, false, reinterpret_cast<const uint8_t*>(g_out), n) != 0) {
      it.gate->sent(h, ms);
    }
  }

  // FR-P8, FR-M4.
  if (!pressure_on) {
    l.gate_pressure.reset();
  } else if (l.gate_pressure.due(s.pressure, l.p_deadband, ms, force)) {
    const size_t n = comms::build_pressure(s, g_out, sizeof g_out);
    topic(t, sizeof t, "state/pressure");
    if (n > 0 && l.mqtt.publish(t, 0, false, reinterpret_cast<const uint8_t*>(g_out), n) != 0) {
      l.gate_pressure.sent(s.pressure, ms);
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
                              ip, read_memory()};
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

// Discovery, on connect, on HA birth, and when a feature setting or a spare's enable changes
// (FR-C8, FR-A9). One message a pass at most: comms/discovery_run has the order and the pace.
void publish_discovery(uint32_t ms) {
  Link&                l = g_link;
  controller::Snapshot s{};
  if (xQueuePeek(q_state, &s, 0) != pdTRUE) return;
  if (l.force_all || std::memcmp(s.features, l.disc_features, sizeof s.features) != 0 ||
      std::memcmp(s.spare_enabled, l.disc_spares, sizeof s.spare_enabled) != 0) {
    l.disc.request();
    std::memcpy(l.disc_features, s.features, sizeof l.disc_features);
    std::memcpy(l.disc_spares, s.spare_enabled, sizeof l.disc_spares);
  }
  if (l.disc.finished()) {
    l.force_states = true;
    LOG_I("comms", "discovery sent");
  }
  char        t[96];
  const char* what = "marker";
  const char* body = comms::kMigrateMarker;
  size_t      n    = sizeof comms::kMigrateMarker - 1;
  bool        ok   = false;
  switch (l.disc.next(ms)) {
    case comms::DiscoveryRun::Step::None: return;
    case comms::DiscoveryRun::Step::Marker:
      ok = comms::marker_topic(l.device_id, t, sizeof t);
      break;
    case comms::DiscoveryRun::Step::Group: {
      const comms::Group g = l.disc.group();
      what                 = comms::wire(g);
      body                 = g_disc;
      n  = comms::build_discovery(g, l.device_id, l.fw, s.features, s.spare_enabled, g_disc,
                                  sizeof g_disc);
      ok = n > 0 && comms::discovery_topic(g, l.device_id, t, sizeof t);
      break;
    }
  }
  const uint16_t packet =
      ok ? l.mqtt.publish(t, 1, true, reinterpret_cast<const uint8_t*>(body), n) : 0;
  l.disc.sent(packet, ms);
  if (packet == 0) {
    LOG_E("comms", "discovery %s publish failed len=%u", what, static_cast<unsigned>(n));
  } else {
    LOG_I("comms", "discovery %s len=%u", what, static_cast<unsigned>(n));
  }
}

// §3.8: on connect, on HA birth, after every accepted cmd/config, and every 60 s.
void publish_config(uint32_t ms) {
  Link& l = g_link;
  if (l.force_all || l.force_states || static_cast<int32_t>(ms - l.next_config_ms) >= 0) {
    l.config_due = true;
  }
  if (!l.config_due) return;
  static double values[config::kKeyCount];
  xSemaphoreTake(g_model, portMAX_DELAY);
  for (size_t i = 0; i < config::kKeyCount; ++i) values[i] = g_cfg.get(static_cast<config::Key>(i));
  xSemaphoreGive(g_model);
  const size_t n = comms::build_config(values, now_seen(), g_out, sizeof g_out);
  char         t[96];
  topic(t, sizeof t, "state/config");
  if (n > 0 && l.mqtt.publish(t, 0, false, reinterpret_cast<const uint8_t*>(g_out), n) != 0) {
    l.config_due     = false;
    l.next_config_ms = ms + 60000;
  }
}

// FR-FL2. Subscribed only while the feature measures. Every subscription gets a new number first, so
// nothing from before it can be joined to what comes after.
void follow_droplet() {
  Link& l = g_link;
  controller::Snapshot s{};
  if (xQueuePeek(q_state, &s, 0) != pdTRUE) return;
  const bool want =
      s.features[static_cast<size_t>(config::Feature::Droplet)] != config::FeatureMode::Off;
  if (want == l.droplet_sub) return;
  if (want) ++g_droplet_link;
  // If either topic fails, both are tried again next pass.
  if (droplet_topics(want)) l.droplet_sub = want;
  if (want == l.droplet_sub) LOG_I("comms", "droplet %s", want ? "subscribed" : "unsubscribed");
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
  l.disc.connected();
  l.droplet_sub = false;
  l.force_all  = true;
  l.backoff_ms = 2000;
  l.up         = true;
  ++l.gen;
  l.outage_due = true;  // FR-A2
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
  if (WiFi.status() != WL_CONNECTED) {
    // The client wouldn't notice until it runs again: end the connection now, so the outage
    // starts when it did.
    if (l.up) {
      LOG_W("comms", "wifi lost");
      link_lost("wifi");
      l.mqtt.disconnect(true);
    }
    return;
  }
  if (!l.sntp_started) {
    l.sntp_started = true;
    sntp_set_time_sync_notification_cb([](timeval*) { g_ntp_synced = true; });
    configTime(0, 0, kNtp1, kNtp2);  // UTC; every hour from then on
  }

  if (!l.mqtt.connected() && l.mqtt.disconnected() &&
      static_cast<int32_t>(ms - l.next_try_ms) >= 0) {
    LOG_I("comms", "mqtt connecting host=%s port=%u", l.net.mqtt_host,
          static_cast<unsigned>(l.net.mqtt_port));
    l.mqtt.connect();
    l.next_try_ms = ms + l.backoff_ms;
    l.backoff_ms  = l.backoff_ms < 60000 ? l.backoff_ms * 2 : 60000;
  }
  // FW-34: with data waiting, the core's connected() reads an errno that its recv() never set. The
  // console's closed socket leaves ENOTCONN there, in this same task, and the live link would be dropped.
  errno = 0;
  l.mqtt.loop();  // may block on a TCP connect; logic never waits on it (§7.2)

  if (l.just_connected) {
    l.just_connected = false;
    link_on_connected();
  }
  if (!l.mqtt.connected()) return;

  follow_droplet();
  publish_discovery(ms);
  MqttResult r;
  while (xQueueReceive(q_result, &r, 0) == pdTRUE) {
    publish_event(r.topic, r.payload, r.len, r.result, r.reason);
    if (std::strcmp(r.topic, "cmd/config") == 0 && std::strcmp(r.result, "accepted") == 0) {
      l.config_due = true;
    }
  }
  publish_config(ms);
  publish_states(ms);
  l.force_all = l.force_states = false;
  const StoreRequest rq{StoreRequest::What::Outage, l.gen};
  if (l.outage_due && xQueueSend(q_store, &rq, 0) == pdTRUE) l.outage_due = false;
  static OutageReply outage;
  while (xQueueReceive(q_outage, &outage, 0) == pdTRUE) publish_outage(outage);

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

// The device page's view (FR-UI1).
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

// Up to 32 lines a pass, so a long dump doesn't hold up MQTT. store refills q_dump meanwhile.
void service_dump() {
  if (g_dump_to == DumpTo::None) return;
  // The session that asked is gone: store stops, and the rest is thrown away.
  if (g_dump_to == DumpTo::Net && !netcon::session_open()) g_dump_cancel = true;
  static DumpLine d;
  for (int i = 0; i < 32 && xQueueReceive(q_dump, &d, pdMS_TO_TICKS(5)) == pdTRUE; ++i) {
    if (d.len == 0) {
      g_dump_to = DumpTo::None;
      return;
    }
    if (g_dump_cancel) continue;
    if (g_dump_to == DumpTo::Net) {
      netcon::on_dump(d.text, d.len);
    } else {
      serial_write(d.text, d.len);
    }
  }
}

void comms_task(void*) {
  // Not on the task watchdog: a TCP connect or DNS lookup may block for seconds, and that
  // must not reboot the controller. logic logs a stall instead.
  g_link.mqtt.onConnect(on_connect);
  g_link.mqtt.onDisconnect(on_disconnect);
  g_link.mqtt.onMessage(on_message);
  g_link.mqtt.onPublish(on_publish_ack);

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

    service_dump();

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
    g_away = g_link.away.effectiveAway(millis() / 1000, g_link.away_stale_s);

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

// The rings' only user, apart from begin() in start().
storage::EspFlashRegion g_flash;
storage::FlashLog       g_flashlog(g_flash);
capture::Files          g_captures(g_flash, storage::kCaptureOffset);

void store_status() {
  const storage::FlashLog::Stats st = g_flashlog.stats();
  char m[log::kMaxLine - 4];
  snprintf(m, sizeof m, "storage=%s torn_at_boot=%d stack_free=%u", st.ok ? "ok" : "unusable",
           st.torn, static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)));
  reply(m);
  snprintf(m, sizeof m, "events seq=%u-%u dropped=%u queue_dropped=%u flash_failures=%u",
           static_cast<unsigned>(st.events_first), static_cast<unsigned>(st.events_next - 1),
           static_cast<unsigned>(st.events_dropped), static_cast<unsigned>(g_event_dropped.load()),
           static_cast<unsigned>(st.event_failures));
  reply(m);
  snprintf(m, sizeof m, "log seq=%u-%u dropped=%u queue_dropped=%u flash_failures=%u",
           static_cast<unsigned>(st.log_first), static_cast<unsigned>(st.log_next - 1),
           static_cast<unsigned>(st.log_dropped), static_cast<unsigned>(g_flog_dropped.load()),
           static_cast<unsigned>(st.log_failures));
  reply(m);
}

void capture_list() {
  char m[log::kMaxLine - 4];
  char c[120];
  for (size_t i = 0; i < g_captures.count(); ++i) {
    capture::format(g_captures.at(i), c, sizeof c);
    snprintf(m, sizeof m, "capture %s", c);
    reply(m);
  }
  snprintf(m, sizeof m, "captures=%u, room for %u s", static_cast<unsigned>(g_captures.count()),
           static_cast<unsigned>(g_captures.roomS()));
  reply(m);
}

// True while the interlock test runs, when an erase could hold up Relay 1. As logic last had it.
bool interlock_testing() {
  static controller::Drive d;
  return xQueuePeek(q_out, &d, 0) == pdTRUE && d.safety.valve_relay && !d.safety.uv_power;
}

// `id` 0: all that can go.
void capture_delete(uint32_t id) {
  size_t left = 0, gone = 0;
  const char* why = "";
  while (left < g_captures.count()) {
    if (interlock_testing()) {
      why = ": stopped for the interlock test";
      break;
    }
    if (gone > 0) vTaskDelay(pdMS_TO_TICKS(50));  // io and logic run between erases
    const uint32_t one = id != 0 ? id : g_captures.at(left).id;
    const auto     r   = g_captures.remove(one, g_ctl.capturePipe());
    if (r == capture::Files::Del::Ok) {
      ++gone;
    } else {
      ++left;
      why = r == capture::Files::Del::Busy     ? ": busy, being saved or read"
            : r == capture::Files::Del::Failed ? ": flash error"
                                               : ": no such capture";
    }
    if (id != 0) break;
  }
  if (id != 0 && gone == 0 && why[0] == '\0') why = ": no such capture";
  char m[80];
  snprintf(m, sizeof m, "captures deleted=%u%s", static_cast<unsigned>(gone), why);
  reply(m);
}

void store_drain(uint32_t ms) {
  static storage::Event e;
  while (xQueueReceive(q_event, &e, 0) == pdTRUE) g_flashlog.event(e, ms);
  static LogLine              l;
  static controller::Snapshot s;
  xQueuePeek(q_state, &s, 0);
  // Bounded, so a line logged on every flash write can't keep this going for ever.
  for (int i = 0; i < 32 && xQueueReceive(q_flog, &l, 0) == pdTRUE; ++i) {
    g_flashlog.line(l.text, l.len, s.unix_s, ms);
  }
}

void store_task(void*) {
  watchdog_subscribe();
  TickType_t last     = xTaskGetTickCount();
  uint32_t   next_cfg = 0;
  bool       dump     = false;  // a dump is running, or its end marker is still to send
  bool       csv      = false;  // it's a capture
  // Here and not in start(): the scan would keep a held relay waiting.
  if (!g_captures.begin(g_ctl.capturePipe())) LOG_E("store", "no room for captures");
  for (;;) {
    const uint32_t ms = millis();
    store_drain(ms);

    if (static_cast<int32_t>(ms - next_cfg) >= 0) {
      next_cfg = ms + 1000;
      xSemaphoreTake(g_model, portMAX_DELAY);
      g_cfg_store.service(ms);
      xSemaphoreGive(g_model);
    }

    g_captures.service(g_ctl.capturePipe(), !interlock_testing());

    StoreRequest rq;
    while (xQueueReceive(q_store, &rq, 0) == pdTRUE) {
      switch (rq.what) {
        case StoreRequest::What::Outage: {
          // comms queued its LinkDown before this request, and the drain above came before
          // the receive; drain again for anything in between.
          store_drain(ms);
          static OutageReply          r;
          static controller::Snapshot s;
          xQueuePeek(q_state, &s, 0);
          r.link_gen = rq.arg;
          r.summary  = g_flashlog.outage(clock::Now{millis() / 1000, s.unix_s});
          xQueueOverwrite(q_outage, &r);
          break;
        }
        case StoreRequest::What::ShowEvents:
        case StoreRequest::What::ShowLog:
          g_flashlog.startDump(rq.what == StoreRequest::What::ShowEvents
                                   ? storage::FlashLog::Which::Events
                                   : storage::FlashLog::Which::Log,
                               rq.arg);
          dump = true;
          csv  = false;
          break;
        case StoreRequest::What::CaptureList:
          capture_list();
          break;
        case StoreRequest::What::CaptureGet:
          if (!g_captures.startRead(rq.arg)) reply("no such capture, or it's still being saved");
          dump = csv = true;  // with nothing to read, only the end marker
          break;
        case StoreRequest::What::CaptureDelete:
          capture_delete(rq.arg);
          break;
        case StoreRequest::What::Status:
          store_status();
          break;
      }
    }

    // As much of the dump as comms has room for; the queues above come first on every pass.
    static DumpLine d;
    if (g_dump_cancel) {
      g_flashlog.cancelDump();
      g_captures.cancelRead();
    }
    while (dump && uxQueueSpacesAvailable(q_dump) > 0) {
      size_t n = 0;
      dump     = csv ? g_captures.nextChunk(d.text, sizeof d.text, &n)
                     : g_flashlog.nextLine(d.text, sizeof d.text, &n);
      d.len    = static_cast<uint8_t>(n);  // 0 marks the end
      xQueueSend(q_dump, &d, 0);
    }

    watchdog_feed();
    vTaskDelayUntil(&last, pdMS_TO_TICKS(dump ? 20 : 100));
  }
}

void spawn(TaskFunction_t fn, const char* name, uint32_t stack, UBaseType_t prio, BaseType_t core) {
  if (xTaskCreatePinnedToCore(fn, name, stack, nullptr, prio, nullptr, core) != pdPASS) {
    LOG_E("app", "task create failed name=%s", name);
  }
}

}  // namespace

void begin_log_queue() {
  q_log  = xQueueCreate(32, sizeof(LogLine));
  q_flog = xQueueCreate(32, sizeof(LogLine));
  log::set_sink(queued_sink);
}

void start(controller::BootReason reason, int64_t rtc_unix, const char* fw,
           const warm::Boot& boot) {
  snprintf(g_link.fw, sizeof g_link.fw, "%s", fw);
  g_model = xSemaphoreCreateMutex();
  q_di    = xQueueCreate(1, sizeof(controller::DiFrame));
  q_out   = xQueueCreate(1, sizeof(controller::Drive));
  q_state = xQueueCreate(1, sizeof(controller::Snapshot));
  q_btn   = xQueueCreate(8, sizeof(uint8_t));
  q_panel = xQueueCreate(4, sizeof(PanelMsg));
  q_refused = xQueueCreate(1, sizeof(const char*));
  q_light   = xQueueCreate(1, sizeof(uint8_t));
  q_cmd   = xQueueCreate(8, sizeof(console::Command));
  q_sim   = xQueueCreate(8, sizeof(console::Command));
  q_mqtt   = xQueueCreate(8, sizeof(MqttRequest));
  q_config = xQueueCreate(4, sizeof(ConfigRequest));
  q_result = xQueueCreate(8, sizeof(MqttResult));
  q_health = xQueueCreate(1, sizeof(comms::HealthAlerts));
  q_net    = xQueueCreate(1, sizeof(ui::NetView));
  q_mb     = xQueueCreate(1, sizeof(modbus::View));
  q_frame  = xQueueCreate(50, sizeof(analog::Frame));  // 2 s: logic's tick can wait on a flash write
  q_droplet = xQueueCreate(16, sizeof(droplet::Message));  // 13 s of them
  q_board  = xQueueCreate(1, sizeof(power::Board));
  q_mbcmd  = xQueueCreate(2, sizeof(uint32_t));
  q_event  = xQueueCreate(16, sizeof(storage::Event));
  q_store  = xQueueCreate(4, sizeof(StoreRequest));
  q_outage = xQueueCreate(1, sizeof(OutageReply));
  q_dump   = xQueueCreate(8, sizeof(DumpLine));
  q_rtc    = xQueueCreate(1, sizeof(int64_t));

  g_clock.update(millis());
  int64_t step = 0;
  if (rtc_unix != 0 && g_clock.setWall(rtc_unix, clock::WallSource::Rtc, &step)) {
    LOG_I("app", "wall from rtc unix=%lld", static_cast<long long>(rtc_unix));
  } else {
    LOG_W("app", "wall unknown: rtc unset");
  }

  if (!g_nvs.begin()) LOG_E("app", "nvs open failed: defaults, every latch set");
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
  // The seeds above must not replace a record that may be sound.
  if (rep.status == storage::LoadStatus::ReadError) g_cfg_store.leaveStored();
  g_trial = ota::running_pending();
  LOG_I("app", "slot=%s trial=%d", ota::running_label(), g_trial);
  LOG_I("app", "config %s schema=%u", storage::wire(rep.status),
        static_cast<unsigned>(rep.stored_schema));
  if (!g_flash.begin() || !g_flashlog.begin()) {
    LOG_E("app", "storage partition unusable: no event or log ring");
  } else {
    const auto st = g_flashlog.stats();
    LOG_I("app", "storage ok events=%u-%u log=%u-%u torn=%d", static_cast<unsigned>(st.events_first),
          static_cast<unsigned>(st.events_next - 1), static_cast<unsigned>(st.log_first),
          static_cast<unsigned>(st.log_next - 1), st.torn);
  }
  // The Boot event goes first, so the alerts begin() raises follow it.
  post_event(storage::make_event(storage::EventKind::Boot, g_clock.now(), "%s fw=%s",
                                 controller::wire(reason), fw));
  g_alerts.setObserver(&g_journal);
  g_ctl.begin(reason, rep, g_clock.now(), boot);
  // Before io starts: its first pass writes a held relay on again, not off (FR-A8).
  const controller::Drive out = g_ctl.drive();
  xQueueOverwrite(q_out, &out);
  if (AQUALINK_SIM) LOG_W("app", "SIMULATION BUILD: inputs simulated, relays held off");

  spawn(io_task, "io", 4096, 5, 1);
  spawn(logic_task, "logic", 6144, 4, 1);
  spawn(ui_task, "ui", 6144, 3, 0);  // drawing: M5GFX takes line buffers from it
  // comms writes USB serial, so it runs on core 1 with the USB interrupt (setup() called
  // Serial.begin() there). In the core's HWCDC, write() flushes the hardware FIFO without a
  // lock; from the other core that flush can land while the interrupt is filling the FIFO,
  // and the rest of that packet is lost. On core 0 a 2 KB burst lost about half its bytes,
  // all accepted by write() (bench, 2026-12-10). io and logic outrank comms on this core.
  spawn(comms_task, "comms", 8192, 2, 1);
  spawn(store_task, "store", 4096, 1, 0);
}

}  // namespace aqualink::app
