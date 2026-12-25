// A simulated GPIO bank (decision 0088): Count pins with outputs, inputs driven from the test,
// pulls, a function select, pads, edge latches, level waits, and faults. It meets every concept of
// gpio.hpp, edge.hpp and level.hpp and passes the contract suite (testing/contract.hpp).
// Freestanding: fixed arrays, no allocation.
//
// The wire level of a pin: a stuck fault's level if one is set; else the pin's output
// level when it drives; else the level the test drives from outside (drive()); else its
// pull (up 1, down 0; with no pull the line keeps its last level). Every change of a
// pin's wire level is an edge, latched if the pin is armed for it, so an output looped
// back to its own input (or a pin read back by the test) shows edges as hardware does.
//
// Faults:
//   stick(pin, level)        the line is held at `level` (a short); writes do not move it
//   unstick(pin)
//   lose_interrupts = true   edges are latched in the hardware status, but poll()
//                            delivers none until it is cleared (an interrupt line that
//                            never fires); clearing it delivers what was latched. Level
//                            waits do not complete meanwhile either
//   unsupported_pads(mask)   pad options the bank refuses (see pad_option)
//   no_edges(pin)            the pin cannot detect edges: arm() is unsupported
#pragma once

#include <array>
#include <cstdint>
#include <utility>
#include <vtr/gpio/edge.hpp>
#include <vtr/gpio/gpio.hpp>
#include <vtr/gpio/level.hpp>
#include <vtr/time/time.hpp>

namespace vtr::gpio::sim {

enum class function : std::uint8_t { input, output, alt0, alt1, alt2, alt3, alt4, alt5 };

// Bits for unsupported_pads(): the options a bank refuses.
enum pad_option : std::uint8_t {
  pad_pull = 1,
  pad_drive = 2,
  pad_slew = 4,
  pad_schmitt = 8,
};

struct pin_state {
  function fn = function::input;
  bool out = false;      // the output latch (what the pin drives when it is an output)
  bool driven = false;   // the test drives the line from outside
  bool external = false; // ... at this level
  bool stuck = false;
  bool stuck_level = false;
  bool wire = false;            // the level on the line now
  gpio::pull pull = pull::none; // never pull::leave
  std::uint8_t drive_ma = 4;
  gpio::slew slew = slew::slow;
  gpio::schmitt schmitt = schmitt::on;
  edge hw_armed = edge::none;  // what the hardware detects
  edge hw_status = edge::none; // latched in hardware, not yet delivered
  bool can_edge = true;
  bool level_watched = false;   // the pin's level interrupt is enabled
  std::uint32_t contention = 0; // output and the test drove opposite levels
};

template <std::uint32_t Count>
class bank {
  friend class level_awaiter<bank>;
  friend class level_waiters<bank>;

public:
  using function_type = function;
  static constexpr std::uint32_t count = Count;

  bank() noexcept = default;
  bank(const bank&) = delete;
  bank& operator=(const bank&) = delete;

  // --- pins -----------------------------------------------------------------------------
  template <pin_index I>
  class pin {
  public:
    pin() noexcept = default;
    pin(bank* b, I i) noexcept : b_(b), i_(i) {}
    pin(pin&& o) noexcept : b_(std::exchange(o.b_, nullptr)), i_(o.i_) {}
    pin& operator=(pin&& o) noexcept {
      if (this != &o) {
        reset();
        b_ = std::exchange(o.b_, nullptr);
        i_ = o.i_;
      }
      return *this;
    }
    pin(const pin&) = delete;
    pin& operator=(const pin&) = delete;
    ~pin() { reset(); }

    [[nodiscard]] bool read() noexcept { return b_->state_[i_.value()].wire; }
    void write(bool v) noexcept { b_->set_out(i_.value(), v); }
    void toggle() noexcept { b_->set_out(i_.value(), !b_->state_[i_.value()].out); }
    result<void> arm(edge e) noexcept { return b_->arm(i_.value(), e); }
    void disarm() noexcept { (void)b_->arm(i_.value(), edge::none); } // cannot fail
    edge_awaiter wait_edge(io::cancel_token t = {}) noexcept {
      return edge_awaiter(b_->latch_[i_.value()], t);
    }
    level_awaiter<bank> wait_level(bool level, io::cancel_token token = {}) noexcept {
      return level_awaiter<bank>(*b_, i_.value(), level, token); // NOLINT(value-call)
    }
    [[nodiscard]] constexpr I index() const noexcept { return i_; }
    explicit operator bool() const noexcept { return b_ != nullptr; }

  private:
    void reset() noexcept {
      if (b_ != nullptr)
        b_->give_back(i_.value());
      b_ = nullptr;
    }
    bank* b_ = nullptr;
    [[no_unique_address]] I i_{};
  };

  // An output starting at `level` (set before the output is enabled, so the line moves
  // once), or an input with `p`. Static pins are checked at compile time.
  template <std::uint32_t N>
  result<pin<static_index<N>>> take_output(bool level) noexcept {
    if (auto r = claims_.template claim_static<N>(); !r)
      return std::unexpected(r.error());
    make_output(N, level);
    return pin<static_index<N>>(this, {});
  }
  result<pin<dynamic_index>> take_output(std::uint32_t n, bool level) noexcept {
    if (auto r = claims_.claim(n); !r)
      return std::unexpected(r.error());
    make_output(n, level);
    return pin<dynamic_index>(this, {n});
  }
  template <std::uint32_t N>
  result<pin<static_index<N>>> take_input(gpio::pull p = pull::none) noexcept {
    if (auto r = claims_.template claim_static<N>(); !r)
      return std::unexpected(r.error());
    make_input(N, p);
    return pin<static_index<N>>(this, {});
  }
  result<pin<dynamic_index>> take_input(std::uint32_t n, gpio::pull p = pull::none) noexcept {
    if (auto r = claims_.claim(n); !r)
      return std::unexpected(r.error());
    make_input(n, p);
    return pin<dynamic_index>(this, {n});
  }

  // --- pin_mux, pad_control ---------------------------------------------------------------
  template <pin_index I>
  result<void> select(I i, function f) noexcept {
    const std::uint32_t n = i.value();
    if (n >= Count)
      return std::unexpected(error::invalid_argument);
    state_[n].fn = f;
    update(n);
    return {};
  }
  template <pin_index I>
  result<void> configure_pad(I i, const pad_config& c) noexcept {
    const std::uint32_t n = i.value();
    if (n >= Count)
      return std::unexpected(error::invalid_argument);
    if ((c.pull != pull::leave && (refused_ & pad_pull)) ||
        (c.drive_ma != 0 && ((refused_ & pad_drive) || !valid_drive(c.drive_ma))) ||
        (c.slew != slew::leave && (refused_ & pad_slew)) ||
        (c.schmitt != schmitt::leave && (refused_ & pad_schmitt)))
      return std::unexpected(error::unsupported);
    pin_state& s = state_[n];
    if (c.pull != pull::leave)
      s.pull = c.pull;
    if (c.drive_ma != 0)
      s.drive_ma = c.drive_ma;
    if (c.slew != slew::leave)
      s.slew = c.slew;
    if (c.schmitt != schmitt::leave)
      s.schmitt = c.schmitt;
    update(n);
    return {};
  }
  // Drive strengths the pads have: 2, 4, 8 and 12 mA.
  static constexpr bool valid_drive(std::uint8_t ma) noexcept {
    return ma == 2 || ma == 4 || ma == 8 || ma == 12;
  }

  // --- io::event_source -----------------------------------------------------------------
  // Delivers latched edges to their latches, completes the level waits whose pin is at the
  // level, and resumes waiters with something to report.
  bool poll() noexcept {
    bool any = false;
    for (std::uint32_t n = 0; n < Count; ++n) {
      pin_state& s = state_[n];
      if (!lose_interrupts && s.hw_status != edge::none) {
        latch_[n].deliver(s.hw_status);
        s.hw_status = edge::none;
        ++delivered_;
      }
      if (!lose_interrupts && s.level_watched)
        if (level_awaiter<bank>* w = levels_.find(n); w != nullptr && w->level() == s.wire)
          w->settle({});
      any = latch_[n].service() || any;
    }
    return levels_.service() || any;
  }

  // The bank has no time of its own, since a pin moves only when the test or an output moves
  // it. So nothing is ever due but what the next poll() delivers, and exec::run can tell that
  // a task waits for what cannot come.
  [[nodiscard]] time::instant next_due() const noexcept {
    for (const pin_state& s : state_)
      if (s.hw_status != edge::none && !lose_interrupts)
        return {};
    return time::instant::max();
  }
  void advance_to(time::instant) noexcept {}

  // --- the test's side ------------------------------------------------------------------
  void drive(std::uint32_t n, bool level) noexcept {
    state_[n].driven = true;
    state_[n].external = level;
    update(n);
  }
  void release(std::uint32_t n) noexcept {
    state_[n].driven = false;
    update(n);
  }
  [[nodiscard]] bool level(std::uint32_t n) const noexcept { return state_[n].wire; }
  [[nodiscard]] const pin_state& state(std::uint32_t n) const noexcept { return state_[n]; }
  [[nodiscard]] bool taken(std::uint32_t n) const noexcept { return claims_.taken(n); }
  [[nodiscard]] std::uint64_t edges_delivered() const noexcept { return delivered_; }

  void stick(std::uint32_t n, bool level) noexcept {
    state_[n].stuck = true;
    state_[n].stuck_level = level;
    update(n);
  }
  void unstick(std::uint32_t n) noexcept {
    state_[n].stuck = false;
    update(n);
  }
  bool lose_interrupts = false;
  void unsupported_pads(std::uint8_t options) noexcept { refused_ = options; }
  void no_edges(std::uint32_t n) noexcept { state_[n].can_edge = false; }

private:
  // What level.hpp's awaiter calls.
  level_waiters<bank>& level_waits() noexcept { return levels_; }
  result<bool> level_now(std::uint32_t n) noexcept { return state_[n].wire; }
  void begin_level_wait(std::uint32_t n, bool) noexcept { state_[n].level_watched = true; }
  void end_level_wait(std::uint32_t n) noexcept { state_[n].level_watched = false; }

  void make_output(std::uint32_t n, bool level) noexcept {
    state_[n].out = level;
    state_[n].fn = function::output;
    update(n);
  }
  void make_input(std::uint32_t n, gpio::pull p) noexcept {
    state_[n].fn = function::input;
    if (p != pull::leave)
      state_[n].pull = p;
    update(n);
  }
  void give_back(std::uint32_t n) noexcept {
    (void)arm(n, edge::none); // disarming cannot fail
    state_[n].level_watched = false;
    if (level_awaiter<bank>* w = levels_.find(n); w != nullptr)
      w->settle(std::unexpected(error::disarmed)); // resumed by the next poll
    state_[n].fn = function::input;                // a released pin stops driving
    update(n);
    claims_.release(n);
  }
  void set_out(std::uint32_t n, bool v) noexcept {
    state_[n].out = v;
    update(n);
  }
  result<void> arm(std::uint32_t n, edge e) noexcept {
    pin_state& s = state_[n];
    if (e != edge::none && !s.can_edge)
      return std::unexpected(error::unsupported);
    s.hw_armed = e;
    s.hw_status = edge::none; // the status is cleared before detection is enabled
    latch_[n].arm(e);
    return {};
  }
  // Recomputes the wire level and latches the edge a change makes.
  void update(std::uint32_t n) noexcept {
    pin_state& s = state_[n];
    const bool drives = s.fn == function::output;
    bool level = s.wire;
    if (s.stuck)
      level = s.stuck_level;
    else if (drives)
      level = s.out;
    else if (s.driven)
      level = s.external;
    else if (s.pull == pull::up)
      level = true;
    else if (s.pull == pull::down)
      level = false;
    if (!s.stuck && drives && s.driven && s.external != s.out)
      ++s.contention;
    if (level == s.wire)
      return;
    s.wire = level;
    const edge e = level ? edge::rising : edge::falling;
    if ((e & s.hw_armed) != edge::none)
      s.hw_status = s.hw_status | e;
  }

  std::array<pin_state, Count> state_{};
  std::array<edge_latch, Count> latch_{};
  level_waiters<bank> levels_; // the suspended level waits
  claims<Count> claims_;
  std::uint8_t refused_ = 0;
  std::uint64_t delivered_ = 0;
};

} // namespace vtr::gpio::sim
