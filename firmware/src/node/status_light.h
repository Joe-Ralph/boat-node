#pragma once
#include <stdint.h>

// The status light: what each code looks like, and when to change the colour.
// Hardware-free, so host tests can watch it. What the codes mean, and why these:
// docs/boatnode-light.md. The app glue asks show() for the colour and writes it.
//
// Codes differ by the number and length of flashes, not by colour alone. A calm
// code is a few 40 ms flashes every 4 s, so the light is dark 97% of the time and
// the chip may sleep in between: next_change_in() says for how long.

enum class LightCode : uint8_t {
  TRACKED,         // green, one flash: a Pi on land has our position
  PASSED_ON,       // blue, two: another boat has taken it to pass on; land hasn't said it came
  NOT_TRACKED,     // orange, three: nobody has it
  SOS_CALLING,     // red, fast
  SOS_ANSWERED,    // green, on almost all the time
  PHONE,           // white, fast, for 5 s: a phone has just connected to this box
};

const char* light_name(LightCode c);

struct Rgb {
  uint8_t r = 0, g = 0, b = 0;
  bool operator==(const Rgb& o) const { return r == o.r && g == o.g && b == o.b; }
  bool operator!=(const Rgb& o) const { return !(*this == o); }
};

struct Flash { uint16_t at_ms, on_ms; Rgb colour; };
struct LightPattern { uint16_t period_ms; uint8_t n; Flash flash[3]; };

const LightPattern& light_pattern(LightCode c);
extern const Flash LOW_BATTERY_FLASH;          // one long red after each round of a calm code

constexpr uint32_t PHONE_LIGHT_MS   = 5000;
constexpr uint32_t LIGHT_PAUSE_MS   = 500;     // dark before a new code starts, so its flashes can be counted
constexpr uint32_t LIGHT_LATE_MS    = 30;      // a change this late spoils the count: start the round again

class StatusLight {
public:
  // The colour for now. Call it in every loop, or at least when next_change_in() has gone by.
  Rgb show(LightCode code, bool battery_low, uint32_t now_ms);

  // How long the colour stays as it is, if nothing happens: a chip that sleeps wakes up then.
  uint32_t next_change_in(uint32_t now_ms) const;

  // A phone has connected.
  void phone(uint32_t now_ms) { phone_ = true; phone_ms_ = now_ms; }

  // Something that blocks comes next (a send takes up to 0.6 s). The caller switches the light off; the round starts again after it.
  void pause() { restart_ = true; }

private:
  LightCode code_ = LightCode::NOT_TRACKED;
  bool     low_ = false;
  bool     restart_ = true;
  uint32_t start_ms_ = 0;          // of this round; can lie ahead
  uint32_t change_ms_ = 0;         // when the colour changes next
  bool     phone_ = false;
  uint32_t phone_ms_ = 0;
};
