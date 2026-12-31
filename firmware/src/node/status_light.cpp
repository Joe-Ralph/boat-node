#include "node/status_light.h"

namespace {
// About 12 mA for each colour at 255 (maker's figure). Up to about 50 ms the eye adds light up, so a short bright flash
// is seen as well as a longer dim one and costs no more: full brightness, 40 ms.
constexpr Rgb GREEN{0, 255, 0}, BLUE{0, 0, 255}, ORANGE{200, 70, 0}, RED{255, 0, 0}, WHITE{80, 80, 80}, SOFT_GREEN{0, 80, 0};
constexpr LightPattern PATTERNS[] = {
  /* TRACKED      */ {4000, 1, {{0, 40, GREEN}}},
  /* PASSED_ON    */ {4000, 2, {{0, 40, BLUE}, {300, 40, BLUE}}},
  /* NOT_TRACKED  */ {4000, 3, {{0, 40, ORANGE}, {300, 40, ORANGE}, {600, 40, ORANGE}}},
  /* SOS_CALLING  */ {250, 1, {{0, 50, RED}}},
  /* SOS_ANSWERED */ {2000, 1, {{0, 1800, SOFT_GREEN}}},
  /* PHONE        */ {200, 1, {{0, 60, WHITE}}},
};
bool calm(LightCode c) { return c == LightCode::TRACKED || c == LightCode::PASSED_ON || c == LightCode::NOT_TRACKED; }
}  // namespace

const Flash LOW_BATTERY_FLASH{2000, 200, {120, 0, 0}};

const LightPattern& light_pattern(LightCode c) { return PATTERNS[(uint8_t)c]; }

const char* light_name(LightCode c) {
  static const char* const NAMES[] = {"tracked", "passed-on", "not-tracked", "sos", "sos-answered", "phone"};
  return NAMES[(uint8_t)c];
}

Rgb StatusLight::show(LightCode code, bool battery_low, uint32_t now_ms) {
  if (phone_ && now_ms - phone_ms_ >= PHONE_LIGHT_MS) phone_ = false;
  if (phone_ && calm(code)) code = LightCode::PHONE;                  // an SOS and its answer are never hidden

  if (code != code_ || restart_ || (int32_t)(now_ms - change_ms_) > (int32_t)LIGHT_LATE_MS) {
    code_ = code;
    restart_ = false;
    start_ms_ = now_ms + (code == LightCode::SOS_CALLING ? 0 : LIGHT_PAUSE_MS);
  }
  low_ = battery_low && calm(code_);

  const LightPattern& p = light_pattern(code_);
  while ((int32_t)(now_ms - start_ms_) >= (int32_t)p.period_ms) start_ms_ += p.period_ms;

  const int32_t t = (int32_t)(now_ms - start_ms_);
  Rgb out;
  int32_t next = t < 0 ? 0 : p.period_ms;
  auto look = [&](const Flash& f) {
    const int32_t on = f.at_ms, off = f.at_ms + f.on_ms;
    if (t >= on && t < off) { out = f.colour; next = off; }
    else if (t < on && on < next) next = on;
  };
  for (uint8_t i = 0; i < p.n; ++i) look(p.flash[i]);
  if (low_) look(LOW_BATTERY_FLASH);
  change_ms_ = start_ms_ + next;
  return out;
}

uint32_t StatusLight::next_change_in(uint32_t now_ms) const {
  if (restart_) return 0;
  const int32_t d = (int32_t)(change_ms_ - now_ms);
  return d > 0 ? (uint32_t)d : 0;
}
