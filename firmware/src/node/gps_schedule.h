#pragma once
#include <stddef.h>
#include <stdint.h>

// When the GPS receiver may sleep. It draws about 40 mA, a third of the whole
// board, and a boat needs a position only when it sends one, once in 30 s to
// 4 min. So it sleeps between sends and wakes 20 s ahead of the next.
// Hardware-free: the app glue (app/boat_main.cpp) says what it hears from the
// receiver and does what tick() asks for. Why these times: docs/boatnode-battery.md.
//
// It never sleeps during an SOS, with a phone connected, with the button down,
// before the first position or for 3 min after it.

constexpr uint32_t GPS_AHEAD_MS         = 20000;      // awake this long before our next send
constexpr uint32_t GPS_NAP_MIN_MS       = 6000;       // a shorter sleep isn't worth a new start
constexpr uint32_t GPS_FIRST_MS         = 600000;     // no position at all since power-on: stay awake this long
constexpr uint32_t GPS_LEARN_MS         = 180000;     // after the first one: it fetches the orbits of the other satellites
constexpr uint32_t GPS_REFRESH_EVERY_MS = 1800000;    // and new ones now and then, which takes
constexpr uint32_t GPS_REFRESH_MS       = 40000;      //   this long with a position and without a break
constexpr uint32_t GPS_TRY_MS           = 45000;      // no position by then: under a roof, or something on top of it
constexpr uint8_t  GPS_LATE             = 3;          // that often not in time for our send: this receiver needs longer, so
constexpr uint32_t GPS_LATE_ON_MS       = 3600000;    //   leave it on for an hour
constexpr uint8_t  GPS_IN_TIME          = 8;          // that many in time in a row: the late ones are forgotten
constexpr uint8_t  GPS_TRIES            = 10;         // that many tries in a row without any: no sky. From then on
constexpr uint32_t GPS_TRY_LONG_MS      = 90000;      //   a longer try
constexpr uint32_t GPS_TRY_REST_MS      = 150000;     //   after this much sleep, whenever we send
constexpr uint8_t  GPS_TRIES_AN_HOUR    = 15;         //   and as long as after power-on about once an hour. Without any since power-on, each is that long
constexpr uint32_t GPS_QUIET_MS         = 3000;       // it talks every second; silent for this long: asleep
constexpr uint32_t GPS_TIMER_LATE_MS    = 5000;       // its own timer wakes it this much later than we do, in case it misses our call
constexpr uint8_t  GPS_BAD_NAPS         = 3;          // that many in a row it didn't sleep, or didn't wake when called: leave it on
constexpr uint32_t GPS_LOST_MS          = 60000;      // silent for this long after its own timer should have woken it: never again

class GpsSchedule {
public:
  enum class Do : uint8_t { NOTHING, SLEEP, WAKE };

  // `never_sleep`: it was lost() before.
  void begin(uint32_t now_ms, bool never_sleep = false);

  // A whole sentence came in. `fix`: with a position in it.
  void heard(bool fix, uint32_t now_ms);

  // Call often. `needed`: it has to be awake now. `send_in_ms`: until our next location goes out, 0 if that isn't known.
  // SLEEP: tell the receiver to sleep for sleep_ms(). WAKE: send it a byte.
  Do tick(bool needed, uint32_t send_in_ms, uint32_t now_ms);

  uint32_t sleep_ms() const { return nap_ms_ + GPS_TIMER_LATE_MS; }
  bool     asleep() const { return asleep_; }
  bool     always_on() const { return bad_naps_ >= GPS_BAD_NAPS; }   // it doesn't do what it is told
  // It slept and didn't come back. Only taking its power away may help, and then it had better not sleep again: the glue remembers this.
  bool     lost() const { return lost_; }
  // It has been on since power-on, as far as we know, and never had a position. Only then is a time without a position worth
  // having: after a sleep it tells the time of its own clock, or the one from before.
  bool     untouched() const { return !had_fix_ && !touched_; }

private:
  void sleep(uint32_t ms, uint32_t now_ms);
  void awake(uint32_t now_ms);
  void late(uint32_t now_ms);

  bool     asleep_ = false;
  uint32_t since_ms_ = 0;            // it sleeps, or is awake, since then
  uint32_t slept_ms_ = 0;            // the last sleep began then
  uint32_t nap_ms_ = 0;
  bool     called_ = false;          // we woke it and it hasn't said anything yet
  uint8_t  calls_ = 0;
  uint32_t called_ms_ = 0;
  uint32_t heard_ms_ = 0;
  uint8_t  bad_naps_ = 0;
  bool     lost_ = false;
  bool     touched_ = false;

  bool     had_fix_ = false;         // ever
  uint32_t first_fix_ms_ = 0;
  uint8_t  fixes_ = 0;               // seconds with a position, without a break
  uint32_t fix_from_ms_ = 0, fix_ms_ = 0;       // the first and the last of them
  uint32_t refreshed_ms_ = 0;
  uint8_t  fails_ = 0;               // tries in a row without a position
  uint8_t  late_ = 0;                // times it had none in time for our send
  uint8_t  in_time_ = 0;             // times in a row it had, since
  uint32_t late_ms_ = 0;             // when that became too many
  bool     judge_ = false;           // it woke, and hasn't had a position since
};

// u-blox RXM-PMREQ: sleep for `ms`, or until a byte arrives. Returns the length.
constexpr size_t GPS_SLEEP_LEN = 16;
size_t gps_sleep_message(uint32_t ms, uint8_t out[GPS_SLEEP_LEN]);
