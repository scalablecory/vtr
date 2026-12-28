// Deterministic simulation core: virtual clock, seeded randomness, totally ordered events
// (by time, then insertion order) and an event trace whose hash identifies a run.
// Same seed + same inputs => same trace. Hosted-only (uses the standard library heap).
// Single-threaded: a world and everything attached to it run on the calling thread, and
// events run only inside poll(), wait() and run().
#pragma once

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/time/time.hpp>

namespace vtr::sim {

// xoshiro256** seeded through splitmix64 (Blackman and Vigna, prng.di.unimi.it): the
// world's one source of randomness, so a seed fixes every random choice of a run.
class rng {
public:
  explicit rng(std::uint64_t seed) noexcept {
    for (auto& w : s_) {
      seed += 0x9e3779b97f4a7c15ull;
      std::uint64_t z = seed;
      z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
      z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
      w = z ^ (z >> 31);
    }
  }
  std::uint64_t next() noexcept {
    std::uint64_t r = rotl(s_[1] * 5, 7) * 9, t = s_[1] << 17;
    s_[2] ^= s_[0];
    s_[3] ^= s_[1];
    s_[1] ^= s_[2];
    s_[0] ^= s_[3];
    s_[2] ^= t;
    s_[3] = rotl(s_[3], 45);
    return r;
  }
  // A value in [0, n) (by modulo, so very slightly biased for n not a power of two); 0
  // for n = 0.
  std::uint64_t below(std::uint64_t n) noexcept { return n ? next() % n : 0; }
  // True with probability p (never for p <= 0, always for p >= 1).
  bool chance(double p) noexcept {
    return p > 0 && static_cast<double>(next() >> 11) * 0x1p-53 < p;
  }

private:
  static std::uint64_t rotl(std::uint64_t x, int k) noexcept { return (x << k) | (x >> (64 - k)); }
  std::uint64_t s_[4];
};

// Something whose operations tasks wait for, as world::who_waits lists it: an io_backend is
// one for its devices.
class wait_lister {
public:
  // Appends a line for each operation that waits (append_wait).
  virtual void list_waits(std::string& out) const = 0;

protected:
  wait_lister() = default;
  virtual ~wait_lister() = default;

private:
  friend class world;
  wait_lister* next_ = nullptr; // the world's list
};
// Appends "  WHAT, since SECONDS s" and a newline.
void append_wait(std::string& out, std::string_view what, vtr::time::instant since);

// What becomes of a message where it arrives, or why it cannot set out.
enum class landing : std::uint8_t {
  taken,      // it is there, for who reads it
  nobody,     // no socket, or no card, has its address
  queue_full, // of those that wait to be read; or to be sent, when it does not set out
};
// What a simulated network did with one message, for who watches a world (world::watch).
struct passage {
  bool frame = false;               // an Ethernet frame, else what a UDP datagram carries
  std::uint64_t from = 0, to = 0;   // a MAC address, or an IPv4 endpoint: address << 16 | port
  std::span<const std::byte> bytes; // as they were sent; valid during the call
  unsigned copies = 1;              // that arrive: 0 when it is lost, 2 when it is doubled
  vtr::time::duration late[2]{};    // each copy's time on the way
  bool damaged = false;             // a copy arrives with a changed byte
  // Not `taken`: it goes nowhere, for this reason, and `copies` is 0.
  landing refused = landing::taken;
  std::uint64_t number = 0; // from 1 in each world; world::passed gives it
};
// Who hears of each message that a world's networks carry.
class watcher {
public:
  // A datagram was sent just now, or a frame, once for each of the segment's other ports; and
  // once more when no port has its address, or when it is refused. True: landed() is to say
  // what becomes of its copies.
  virtual bool passed(const passage& message) noexcept = 0;
  // A copy of that message has arrived just now.
  virtual void landed(std::uint64_t number, landing how) noexcept = 0;
  // The world ends, and with it the watching.
  virtual void ended() noexcept = 0;

protected:
  ~watcher() = default;
};

// The simulated world: virtual time, its event queue, its randomness and its trace. The
// devices (devices.hpp) and clocks attached to it keep a pointer to it: it must outlive
// them.
class world {
public:
  explicit world(std::uint64_t seed = 1) : seed_(seed), rng_(seed) {}
  world(const world&) = delete;
  world& operator=(const world&) = delete;
  ~world() {
    if (watcher_ != nullptr)
      watcher_->ended();
  }

  [[nodiscard]] vtr::time::instant now() const noexcept { return now_; }
  rng& random() noexcept { return rng_; }

  // Schedules `fn` to run at `when` (a time already past is taken as now); events at one
  // time run in the order they were scheduled.
  void at(vtr::time::instant when, std::function<void()> fn);
  void after(vtr::time::duration d, std::function<void()> fn) { at(now_ + d, std::move(fn)); }

  // event_source: runs every event due at the current time. True if any ran.
  bool poll();
  // blocking_event_source: advances virtual time to the next event or `deadline`,
  // whichever is first, then runs what is due. Never blocks the host. With no event and no
  // deadline it returns at once, time unchanged: a loop of the caller's own sees the stall
  // (pending_events() is 0) and can print who_waits(). exec::run and its kin call stalled().
  void wait(vtr::time::instant deadline);

  // For exec::event_loop, which calls it when nothing is ready and no timer is armed.
  // Returns while an event is scheduled. With none, nothing can happen any more: panics,
  // with the seed, the time, who_waits(), the last trace record and `spawned`, the number of
  // tasks that executor::spawn started and that have not ended.
  void stalled(std::size_t spawned) const;
  // The operations on this world's devices that wait now, a line for each: what, on which
  // device, since when. A stream's number is the first value of its trace records. Tasks
  // that wait for each other (an event, a queue, a when_all) are not known here.
  [[nodiscard]] std::string who_waits() const;
  // who_waits asks `lister` until it is removed, which it must be before it ends.
  void add(wait_lister& lister) noexcept;
  void remove(wait_lister& lister) noexcept;

  // Starts `t` and drives events until it finishes. False if the simulation runs out of
  // events first (deadlock) or the next event lies more than `limit` past the start. After
  // false the task is left suspended and its frame is not freed; the completion flag it
  // would set lived in run's frame, so no event that could finish it may run afterwards.
  // Throws: out_of_space (no_space) when there is no memory to start `t`, which is then
  // destroyed unstarted.
  bool run(vtr::task<void> t, vtr::time::duration limit = vtr::time::seconds(24 * 3600));

  [[nodiscard]] std::size_t pending_events() const noexcept { return events_.size(); }
  // When the earliest event is due; instant::max() with none.
  [[nodiscard]] vtr::time::instant next_event() const noexcept {
    return events_.empty() ? vtr::time::instant::max() : events_.front().when;
  }

  // Trace: every component records what it did; the hash summarises a run for replay checks.
  // Each record folds the current time, `kind` and the two values into an FNV-1a hash and
  // goes to the sink, when one is set.
  void trace(std::string_view kind, std::uint64_t a = 0, std::uint64_t b = 0) noexcept;
  [[nodiscard]] std::uint64_t trace_hash() const noexcept { return hash_; }
  [[nodiscard]] std::uint64_t trace_count() const noexcept { return trace_count_; }
  void set_trace_sink(
      std::function<void(vtr::time::instant, std::string_view, std::uint64_t, std::uint64_t)>
          sink) {
    sink_ = std::move(sink);
  }

  // Tells `who` of each message from now on; null ends that. It changes nothing: no draw, no
  // event and no trace record depends on it.
  void watch(watcher* who) noexcept { watcher_ = who; }
  [[nodiscard]] bool watched() const noexcept { return watcher_ != nullptr; }
  // For the devices, which call it for each message, and landed() for each copy with the
  // number that this returned: 0 when nobody wants to hear of it.
  std::uint64_t passed(passage message) noexcept {
    message.number = ++passages_;
    return watcher_ != nullptr && watcher_->passed(message) ? message.number : 0;
  }
  void landed(std::uint64_t number, landing how) noexcept {
    if (watcher_ != nullptr && number != 0)
      watcher_->landed(number, how);
  }

private:
  struct event {
    vtr::time::instant when;
    std::uint64_t seq;
    std::function<void()> fn;
  };
  struct later {
    bool operator()(const event& a, const event& b) const noexcept {
      return a.when != b.when ? a.when > b.when : a.seq > b.seq;
    }
  };
  bool run_due();

  vtr::time::instant now_{}; // virtual time: advanced by wait() and run() only
  std::uint64_t seed_;       // for stalled()'s message: the run to repeat
  rng rng_;
  std::vector<event> events_;                  // a min-heap under `later`
  std::uint64_t seq_ = 0;                      // the next event's insertion number (ties in time)
  std::uint64_t hash_ = 0xcbf29ce484222325ull; // FNV-1a over every trace record
  std::uint64_t trace_count_ = 0;
  wait_lister* listers_ = nullptr;
  watcher* watcher_ = nullptr;      // set by watch()
  std::uint64_t passages_ = 0;      // messages so far
  char last_kind_[24]{};            // the last trace record's kind, cut to fit, for stalled()
  vtr::time::instant last_trace_{}; // and its time
  std::function<void(vtr::time::instant, std::string_view, std::uint64_t, std::uint64_t)> sink_;
};

// The world's clock, satisfying vtr::time::clock. It stands still between two events, which a
// real one never does: code that reads the time twice and needs both readings to agree (a
// question "due at now()" that is compared with a second now()) works on it, and fails or
// spins on a machine. move_at_each_reading makes such code fail here.
class virtual_clock {
public:
  explicit virtual_clock(world& w) noexcept : w_(&w) {}
  [[nodiscard]] vtr::time::instant now() const noexcept {
    ++readings_;
    ahead_ += step_;
    return w_->now() + ahead_;
  }
  // From now on each reading is `step` later than the time that passed since the one before;
  // zero ends that. The clock stays ahead of the world by the steps it made, so what waits for
  // a moment of this clock wakes that much late, and a run still repeats.
  void move_at_each_reading(vtr::time::duration step) noexcept { step_ = step; }
  // How often it was read: a loop that spins reads it without end.
  [[nodiscard]] std::uint64_t readings() const noexcept { return readings_; }

private:
  world* w_;
  vtr::time::duration step_{};
  mutable vtr::time::duration ahead_{}; // all steps so far
  mutable std::uint64_t readings_ = 0;
};

static_assert(vtr::time::clock<virtual_clock>);

// The simulator's entropy source: deterministic for a seed, so secrets (ISN keys, DHCP
// xids, mDNS delays) replay exactly. Passes the shared entropy contract.
using entropy = vtr::random::seeded_source;

} // namespace vtr::sim
