// SPDX-License-Identifier: MIT
//
// Draws the panel's screens to image files on the host, with the firmware's own render and paint
// code and the same fonts (FW-28). For checking a layout and for the user guide's pictures.
// scripts/panel_preview.sh builds and runs it, after a `pio run` has fetched the fonts.

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "ui/paint.h"

#define PROGMEM
struct GFXglyph {
  uint32_t bitmapOffset;
  uint8_t  width, height, xAdvance;
  int8_t   xOffset, yOffset;
};
struct GFXfont {
  uint8_t*  bitmap;
  GFXglyph* glyph;
  uint16_t  first, last;
  uint8_t   yAdvance;
};
#include "FreeSans9pt7b.h"
#include "FreeSansBold9pt7b.h"
#include "FreeSansBold12pt7b.h"
#include "FreeSansBold18pt7b.h"

using namespace aqualink;
using namespace aqualink::ui;

namespace {

const GFXfont& font(Font f) {
  switch (f) {
    case Font::Large:  return FreeSansBold18pt7b;
    case Font::Medium: return FreeSansBold12pt7b;
    case Font::Small:  return FreeSansBold9pt7b;
    default:           return FreeSans9pt7b;
  }
}

class Image : public Canvas {
 public:
  uint32_t px[kHeight][kWidth] = {};
  int      clipped             = 0;

  void clearPanel() override { std::memset(px, 0, sizeof px); }
  void begin(int16_t x, int16_t y, int16_t w, int16_t h, Color bg, Color fg) override {
    x_ = x, y_ = y, w_ = w, h_ = h, bg_ = rgb(bg), fg_ = rgb(fg);
    fill(0, 0, w, h, bg_);
  }
  void rect(int16_t x, int16_t y, int16_t w, int16_t h, Ink ink) override {
    fill(x, y, w, h, color(ink));
  }
  void disc(int16_t cx, int16_t cy, int16_t r, Ink ink) override {
    for (int y = -r; y <= r; ++y)
      for (int x = -r; x <= r; ++x)
        if (x * x + y * y <= r * r + r / 2) dot(cx + x, cy + y, color(ink));
  }
  void triangle(int16_t x0, int16_t y0, int16_t x1, int16_t y1, int16_t x2, int16_t y2) override {
    auto edge = [](int ax, int ay, int bx, int by, int x, int y) {
      return (bx - ax) * (y - ay) - (by - ay) * (x - ax);
    };
    for (int y = 0; y < h_; ++y)
      for (int x = 0; x < w_; ++x) {
        const int a = edge(x0, y0, x1, y1, x, y), b = edge(x1, y1, x2, y2, x, y),
                  c = edge(x2, y2, x0, y0, x, y);
        if ((a >= 0 && b >= 0 && c >= 0) || (a <= 0 && b <= 0 && c <= 0)) dot(x, y, fg_);
      }
  }
  int16_t textWidth(Font f, const char* s) override {
    int w = 0;
    for (; *s; ++s) w += font(f).glyph[*s - 0x20].xAdvance;
    return static_cast<int16_t>(w);
  }
  void text(Font f, const char* s, int16_t x, int16_t baseline) override {
    if (x + textWidth(f, s) > w_) {
      ++clipped;
      std::printf("  clipped: \"%s\"\n", s);
    }
    for (; *s; ++s) {
      const GFXglyph& g   = font(f).glyph[*s - 0x20];
      const uint8_t*  bm  = font(f).bitmap + g.bitmapOffset;
      int             bit = 0;
      for (int yy = 0; yy < g.height; ++yy)
        for (int xx = 0; xx < g.width; ++xx, ++bit)
          if (bm[bit / 8] & (0x80 >> (bit % 8))) dot(x + g.xOffset + xx, baseline + g.yOffset + yy, fg_);
      x = static_cast<int16_t>(x + g.xAdvance);
    }
  }
  void end() override {}

 private:
  uint32_t color(Ink ink) const {
    switch (ink) {
      case Ink::Bg:    return bg_;
      case Ink::White: return rgb(Color::White);
      case Ink::Lock:  return rgb(Color::Yellow);
      case Ink::Fg:    break;
    }
    return fg_;
  }
  void dot(int x, int y, uint32_t c) {
    if (x >= 0 && y >= 0 && x < w_ && y < h_) px[y_ + y][x_ + x] = c;
  }
  void fill(int x, int y, int w, int h, uint32_t c) {
    for (int j = y; j < y + h; ++j)
      for (int i = x; i < x + w; ++i) dot(i, j, c);
  }
  int      x_ = 0, y_ = 0, w_ = 0, h_ = 0;
  uint32_t bg_ = 0, fg_ = 0;
};

// A sheet of screens, `cols` across, each 2x with a gap.
void write_sheet(const std::string& path, const std::vector<Image>& v, int cols) {
  constexpr int kGap = 16, kZoom = 2;
  const int     rows = (static_cast<int>(v.size()) + cols - 1) / cols;
  const int     w    = cols * (kWidth * kZoom + kGap) + kGap;
  const int     h    = rows * (kHeight * kZoom + kGap) + kGap;
  std::vector<uint8_t> out(static_cast<size_t>(w * h * 4), 0xC0);
  for (size_t n = 0; n < v.size(); ++n) {
    const int ox = kGap + static_cast<int>(n) % cols * (kWidth * kZoom + kGap);
    const int oy = kGap + static_cast<int>(n) / cols * (kHeight * kZoom + kGap);
    for (int y = 0; y < kHeight * kZoom; ++y)
      for (int x = 0; x < kWidth * kZoom; ++x) {
        const uint32_t c = v[n].px[y / kZoom][x / kZoom];
        uint8_t*       p = &out[static_cast<size_t>(((oy + y) * w + ox + x) * 4)];
        p[0] = c & 0xFF, p[1] = (c >> 8) & 0xFF, p[2] = (c >> 16) & 0xFF;
      }
  }
  uint8_t head[54] = {'B', 'M'};
  auto    put      = [&](int at, int32_t x) { std::memcpy(head + at, &x, 4); };
  put(2, 54 + w * h * 4), put(10, 54), put(14, 40), put(18, w), put(22, -h);
  head[26] = 1, head[28] = 32;
  FILE* f = std::fopen(path.c_str(), "wb");
  if (!f) std::exit(1);
  std::fwrite(head, 1, sizeof head, f);
  std::fwrite(out.data(), 1, out.size(), f);
  std::fclose(f);
}

controller::Snapshot water_on() {
  controller::Snapshot s{};
  s.started            = true;
  s.mono_s             = 3 * 86400 + 4 * 3600 + 5 * 60;
  s.rollup             = alerts::Rollup::Ok;
  s.uv.state           = interlock::UvState::Ready;
  s.uv.power           = true;
  s.uv.pending_s       = -1;
  s.valve.state        = interlock::ValveState::Open;
  s.valve.relay        = true;
  s.valve.mode         = interlock::ValveMode::OpenRequest;
  s.valve.pending_s    = -1;
  s.system.on          = true;
  s.system.phase       = interlock::Phase::On;
  s.system.phase_s     = -1;
  s.restart_s          = -1;
  s.mains              = 1;
  s.control_mode       = config::ControlMode::Manual;
  s.features[0]        = config::FeatureMode::On;
  s.pressure.p[0]      = {};
  s.pressure.p[0].valid = s.pressure.p[1].valid = s.pressure.dp_valid = true;
  s.pressure.p[0].psi  = 48.2f;
  s.pressure.p[1].psi  = 44.1f;
  s.pressure.dp        = 4.1f;
  s.lamp.lamp_h_tenths = 41230;
  s.lamp.lamp_d        = 172;
  s.features[static_cast<size_t>(config::Feature::Temperature)] = config::FeatureMode::On;
  s.temperature.p[0].f = 52.4f;
  s.temperature.p[1].f = 58.1f;
  s.temperature.p[2].f = 61.7f;
  return s;
}

controller::Snapshot water_off() {
  controller::Snapshot s = water_on();
  s.uv.state             = interlock::UvState::Off;
  s.uv.power             = false;
  s.valve.state          = interlock::ValveState::Closed;
  s.valve.relay          = false;
  s.valve.mode           = interlock::ValveMode::Closed;
  s.system.on            = false;
  s.system.phase         = interlock::Phase::Off;
  return s;
}

alerts::AlertRecord rec(alerts::AlertId id, alerts::Severity sev, const char* why) {
  alerts::AlertRecord r{};
  r.id       = id;
  r.severity = sev;
  r.active   = true;
  std::snprintf(r.reason, sizeof r.reason, "%s", why);
  return r;
}

std::vector<Image> g_sheet;
int                g_clipped = 0;

void shoot(const View& v) {
  Screen now{}, shown{};
  bool   first = true;
  render(v, &now);
  Image img;
  paint(now, &shown, &first, &img);
  g_clipped += img.clipped;
  g_sheet.push_back(img);
}
View of(const controller::Snapshot& s) {
  View v;
  v.snap = &s;
  return v;
}

}  // namespace

int main(int argc, char** argv) {
  const std::string dir = argc > 1 ? argv[1] : ".";
  using alerts::AlertId;
  using alerts::Severity;
  using interlock::Phase;

  // The overview.
  controller::Snapshot on = water_on(), off = water_off();
  shoot(of(on));
  controller::Snapshot s = water_off();
  s.system.on            = true;
  s.uv.state             = interlock::UvState::Warming;
  s.system.phase         = Phase::UvWarming;
  s.system.phase_s       = 192;
  shoot(of(s));
  off.system.locked = true;
  shoot(of(off));
  off.system.locked = false;
  View vh           = of(off);
  vh.lock_hint      = true;
  shoot(vh);
  controller::Snapshot lk = water_on();
  lk.system.locked        = true;
  shoot(of(lk));
  controller::Snapshot fault = water_off();
  fault.rollup               = alerts::Rollup::Fault;
  fault.any_latch            = true;
  fault.uv.fault_latched     = true;
  fault.alerts_shown = fault.to_clear = 1;
  const alerts::AlertRecord uv[]      = {rec(AlertId::UvFault, Severity::Alarm, "Not ready 300 s after warm-up")};
  View                      vf        = of(fault);
  vf.recs                             = uv;
  vf.n_recs = vf.alert_count = 1;
  shoot(vf);
  controller::Snapshot low = water_on();
  low.rollup               = alerts::Rollup::Attention;
  low.alerts_shown = low.to_clear    = 1;
  low.pump_on                        = 1;
  low.pressure.p[0].psi              = 14.0f;
  const alerts::AlertRecord lowr[]   = {rec(AlertId::LowPressure, Severity::Warning, "P1 14.0 psi")};
  View                      vl       = of(low);
  vl.recs                            = lowr;
  vl.n_recs = vl.alert_count = 1;
  shoot(vl);
  View vr   = of(on);
  vr.remind = true;
  shoot(vr);
  s               = water_on();
  s.system.on     = false;
  s.uv.pending    = interlock::Pending::Off;
  s.uv.pending_s  = 520;
  s.system.phase  = Phase::OffWait;
  s.system.phase_s = 520;
  shoot(of(s));
  View vn = of(off);
  vn.note = refusal_text("interlock: uv_not_ready");
  shoot(vn);
  write_sheet(dir + "/overview.bmp", g_sheet, 2);
  g_sheet.clear();

  // Control and confirm.
  View vc     = of(on);
  vc.page     = Page::Control;
  vc.selected = Item::Uv;
  shoot(vc);
  View vo     = of(s);
  vo.page     = Page::Control;
  vo.selected = Item::OffNow;
  shoot(vo);
  controller::Snapshot a = water_on();
  a.control_mode         = config::ControlMode::Auto;
  View va                = of(a);
  va.page                = Page::Control;
  shoot(va);
  a.system.locked = true;
  va.selected     = Item::Lock;
  shoot(va);
  View vk  = of(lk);
  vk.page  = Page::Sensors;
  shoot(vk);
  for (Action x : {Action::UvOff, Action::SystemOff, Action::OffNow, Action::SystemOn, Action::UvOn,
                   Action::ValveOpen, Action::ValveClose, Action::Lock, Action::Unlock}) {
    View c  = of(x == Action::SystemOn || x == Action::UvOn || x == Action::ValveOpen ? off : on);
    c.armed = x;
    shoot(c);
  }
  // Locking while UV OFF IN counts down, with UV on and the valve shut, and while UV warms up.
  controller::Snapshot shut = on, warm = on;
  shut.valve.relay = warm.valve.relay = false;
  shut.valve.mode                     = interlock::ValveMode::Closed;
  for (const controller::Snapshot* l : {&s, &shut, &warm}) {
    View c  = of(*l);
    c.armed = Action::Lock;
    shoot(c);
  }
  View cc  = vf;
  cc.armed = Action::Clear;
  shoot(cc);
  const alerts::AlertRecord many[] = {
      rec(AlertId::ValveCircuitFault, Severity::Alarm, "Relay on, no 12 V at the valve"),
      rec(AlertId::PressureSwitchTripped, Severity::Alarm, "P1 11.4 psi"),
      rec(AlertId::LampAge, Severity::Warning, "11 months"),
      rec(AlertId::UnexpectedReset, Severity::Warning, "watchdog"),
      rec(AlertId::ValveCloseUnconfirmed, Severity::Warning, "powered 12 s"),
      rec(AlertId::PumpStartDegraded, Severity::Warning, "x")};
  controller::Snapshot sm = fault;
  sm.uv.fault_latched     = false;
  sm.valve.circuit_fault_latched = true;
  sm.alerts_shown = sm.to_clear = 6;
  View vm                       = of(sm);
  vm.recs                       = many;
  vm.n_recs = vm.alert_count = 6;
  View cm                    = vm;
  cm.armed                   = Action::Clear;
  shoot(cm);
  write_sheet(dir + "/control.bmp", g_sheet, 2);
  g_sheet.clear();

  // Info pages, and the widest banners.
  vm.page = Page::Alerts;
  shoot(vm);
  const alerts::AlertRecord long_one[] = {
      rec(AlertId::ValveCloseUnconfirmed, Severity::Warning,
          "May be part open: 47 s of power. Backup: manual gate valve")};
  View vw   = vl;
  vw.recs   = long_one;
  vw.page   = Page::Alerts;
  shoot(vw);
  View vs = of(on);
  vs.page = Page::Sensors;
  shoot(vs);
  vs.page = Page::Temperature;
  shoot(vs);
  controller::Snapshot probe    = on;
  probe.temperature.p[2].f      = NAN;
  probe.temperature.p[2].fault  = temperature::Fault::Short;
  View vp                       = of(probe);
  vp.page                       = Page::Temperature;
  shoot(vp);
  NetView net{};
  net.configured = net.wifi_up = net.mqtt_up = true;
  net.rssi_dbm                               = -67;
  std::snprintf(net.ip, sizeof net.ip, "192.168.100.200");
  std::snprintf(net.fw, sizeof net.fw, "0.1.0+gdcc90de-dirty");
  View vd = of(on);
  vd.net  = &net;
  vd.page = Page::Device;
  shoot(vd);
  vm.page = Page::Overview;
  shoot(vm);
  // The longest title of each kind as the lead alert, for the fit.
  for (AlertId id : {AlertId::InterlockFault, AlertId::ValveBranchFault, AlertId::PressureSwitchTripped}) {
    const alerts::AlertRecord one[] = {rec(id, Severity::Alarm, "why")};
    View                      w     = of(fault);
    w.recs                          = one;
    w.n_recs = w.alert_count = 1;
    shoot(w);
  }
  View vsim = of(on);
  vsim.sim  = true;
  shoot(vsim);
  write_sheet(dir + "/pages.bmp", g_sheet, 2);
  std::printf("%d clipped\n", g_clipped);
  return 0;
}
