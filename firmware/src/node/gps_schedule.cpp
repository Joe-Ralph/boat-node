#include "node/gps_schedule.h"

void GpsSchedule::begin(uint32_t now_ms, bool never_sleep) {
  *this = GpsSchedule();
  if (never_sleep) bad_naps_ = GPS_BAD_NAPS;
  since_ms_ = heard_ms_ = called_ms_ = now_ms;       // it may still be asleep if only the chip restarted: tick() calls it then
}

void GpsSchedule::awake(uint32_t now_ms) {
  asleep_ = false;
  since_ms_ = heard_ms_ = now_ms;
  fixes_ = 0;
  judge_ = true;
}

void GpsSchedule::late(uint32_t now_ms) {
  in_time_ = 0;
  if (late_ < GPS_LATE && ++late_ == GPS_LATE) late_ms_ = now_ms;
}

void GpsSchedule::sleep(uint32_t ms, uint32_t now_ms) {
  asleep_ = touched_ = true;
  since_ms_ = slept_ms_ = now_ms;
  nap_ms_ = ms;
  called_ = false;
  calls_ = 0;
}

void GpsSchedule::heard(bool fix, uint32_t now_ms) {
  if (asleep_) {
    if (now_ms - since_ms_ < GPS_QUIET_MS) return;                       // the rest of what it was saying
    if (now_ms - since_ms_ + GPS_QUIET_MS < nap_ms_ && bad_naps_ < GPS_BAD_NAPS) ++bad_naps_;     // it never slept
    awake(now_ms);
  } else if (called_) {
    called_ = false;
    if (calls_ == 1) bad_naps_ = 0;                                      // slept, and woke when called
    else if (bad_naps_ < GPS_BAD_NAPS) ++bad_naps_;
  }
  heard_ms_ = now_ms;

  if (!fix) return;
  if (!had_fix_) { had_fix_ = true; first_fix_ms_ = refreshed_ms_ = now_ms; }
  if (fixes_ == 0 || now_ms - fix_ms_ > GPS_QUIET_MS) { fixes_ = 0; fix_from_ms_ = now_ms; }
  if (fixes_ < 255) ++fixes_;
  if (judge_) {                                                          // the first since it woke
    judge_ = false;
    if (now_ms - since_ms_ > GPS_AHEAD_MS) late(now_ms);
    else if (late_ < GPS_LATE && ++in_time_ >= GPS_IN_TIME) late_ = in_time_ = 0;
  }
  fix_ms_ = now_ms;
  if (now_ms - fix_from_ms_ >= GPS_REFRESH_MS) refreshed_ms_ = now_ms;
}

GpsSchedule::Do GpsSchedule::tick(bool needed, uint32_t send_in_ms, uint32_t now_ms) {
  const uint32_t t = now_ms - since_ms_;

  if (asleep_) {
    const bool by_send = had_fix_ && fails_ < GPS_TRIES;
    if (!needed && t < nap_ms_ && !(by_send && send_in_ms <= GPS_AHEAD_MS)) return Do::NOTHING;
    awake(now_ms);
    called_ = true;
    calls_ = 1;
    called_ms_ = now_ms;
    return Do::WAKE;
  }

  if (now_ms - heard_ms_ >= GPS_QUIET_MS) {          // nothing from it: call (again)
    if (now_ms - called_ms_ < GPS_QUIET_MS) return Do::NOTHING;
    called_ms_ = now_ms;
    touched_ = true;
    if (calls_ < 255) ++calls_;
    if (called_ && now_ms - slept_ms_ >= sleep_ms() + GPS_LOST_MS) { lost_ = true; bad_naps_ = GPS_BAD_NAPS; }
    return Do::WAKE;
  }

  if (needed || always_on()) return Do::NOTHING;
  if (had_fix_ && now_ms - first_fix_ms_ < GPS_LEARN_MS) return Do::NOTHING;

  const uint32_t room = send_in_ms > GPS_AHEAD_MS ? send_in_ms - GPS_AHEAD_MS : 0;
  const bool good = fixes_ >= 3 && now_ms - fix_ms_ < GPS_QUIET_MS;
  const bool refresh = had_fix_ && now_ms - refreshed_ms_ >= GPS_REFRESH_EVERY_MS;
  if (good) {
    fails_ = 0;
    if (late_ >= GPS_LATE) {
      if (now_ms - late_ms_ < GPS_LATE_ON_MS) return Do::NOTHING;
      late_ = GPS_LATE - 1;                          // let it sleep once more: late again, and it stays on for the next hour
    }
    // Awake until our location has gone out: then the next send is far enough away.
    if (room < GPS_NAP_MIN_MS || (refresh && t < GPS_TRY_LONG_MS)) return Do::NOTHING;
    sleep(room, now_ms);
    return Do::SLEEP;
  }

  // No position. How long to go on trying? As after power-on if it has none since then, if it may just be slow, and now and then.
  const bool longest = !had_fix_ || fails_ == GPS_TRIES || (late_ >= GPS_LATE && fails_ <= GPS_LATE);
  const uint32_t limit = longest ? GPS_FIRST_MS : fails_ > GPS_TRIES || refresh ? GPS_TRY_LONG_MS : GPS_TRY_MS;
  if ((fixes_ ? now_ms - fix_ms_ : t) < limit) return Do::NOTHING;      // from the last one it had
  if (++fails_ >= GPS_TRIES + GPS_TRIES_AN_HOUR) fails_ = GPS_TRIES;
  if (judge_) { judge_ = false; late(now_ms); }
  if (!had_fix_ || fails_ >= GPS_TRIES) sleep(GPS_TRY_REST_MS, now_ms);
  else if (room >= GPS_NAP_MIN_MS) sleep(room, now_ms);
  else { since_ms_ = now_ms; fixes_ = 0; return Do::NOTHING; }           // our send is near: the next try starts at once
  return Do::SLEEP;
}

size_t gps_sleep_message(uint32_t ms, uint8_t out[GPS_SLEEP_LEN]) {
  const uint8_t head[] = {0xB5, 0x62, 0x02, 0x41, 8, 0};
  size_t n = 0;
  for (uint8_t b : head) out[n++] = b;
  for (int i = 0; i < 4; ++i) out[n++] = (uint8_t)(ms >> (8 * i));
  const uint8_t backup[] = {2, 0, 0, 0};
  for (uint8_t b : backup) out[n++] = b;
  uint8_t a = 0, c = 0;
  for (size_t i = 2; i < n; ++i) { a += out[i]; c += a; }
  out[n++] = a;
  out[n++] = c;
  return n;
}
