// The block that a mailbox shares with its senders (vtr/sync/detail/mail.hpp), in every
// schedule of two senders and the loop with up to two preemptions, under sequential
// consistency and under total store order (vtr/testing/model.hpp): nothing is lost, everybody
// ends, no bell is rung that has gone, and nothing is used after it was freed.
#include <array>
#include <cstdint>
#include <exception>
#include <memory>
#include <optional>
#include <set>
#include <type_traits>
#include <utility>
#include <vtr/sync/detail/mail.hpp>
#include <vtr/testing/model.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
namespace model = vtr::testing::model;
using sync::detail::fault;

namespace {

// Every atomic that lives now, and whether one was used that does not.
std::set<const void*>& live_words() {
  static std::set<const void*> all;
  return all;
}
bool misused = false;

// The model's atomic with what mail.hpp needs besides: a read-modify-write of each kind, a
// wait that only a notify ends, and a look whether it is still there.
template <class T, bool Tso>
class word {
  using memory = std::conditional_t<Tso, model::tso_atomic<T>, model::atomic<T>>;

public:
  word(T first = T{}) : in_(first) { live_words().insert(this); } // NOLINT: like std::atomic
  word(const word&) = delete;
  word& operator=(const word&) = delete;
  ~word() {
    model::drain_stores(); // none may land in what is freed
    live_words().erase(this);
  }
  T load(std::memory_order order = std::memory_order_seq_cst) const {
    look();
    return in_.load(order);
  }
  void store(T next, std::memory_order order = std::memory_order_seq_cst) {
    look();
    in_.store(next, order);
  }
  T exchange(T next, std::memory_order order = std::memory_order_seq_cst) {
    look();
    return in_.exchange(next, order);
  }
  bool compare_exchange_weak(T& expected, T next,
                             std::memory_order order = std::memory_order_seq_cst) {
    look();
    return in_.compare_exchange_weak(expected, next, order);
  }
  T fetch_add(T amount, std::memory_order = std::memory_order_seq_cst) {
    return change([&](T old) { return static_cast<T>(old + amount); });
  }
  T fetch_sub(T amount, std::memory_order = std::memory_order_seq_cst) {
    return change([&](T old) { return static_cast<T>(old - amount); });
  }
  T fetch_or(T bits, std::memory_order = std::memory_order_seq_cst) {
    return change([&](T old) { return static_cast<T>(old | bits); });
  }
  // Looks and sleeps in one step, as a futex does.
  void wait(T old) const {
    for (;;) {
      const int seen = notified_;
      look();
      if (in_.load() != old)
        return;
      while (notified_ == seen)
        model::spin_pause();
    }
  }
  void notify_all() {
    look();
    const model::around a;
    model::drain_stores();
    ++notified_;
    ++model::memory_changes;
  }

private:
  void look() const { misused |= !live_words().contains(this); }
  template <class Next>
  T change(Next next) {
    look();
    const model::around a;
    model::drain_stores();
    const T old = in_.value;
    in_.value = next(old);
    if (in_.value != old)
      ++model::memory_changes;
    return old;
  }
  memory in_;
  int notified_ = 0;
};

// The work of the first sender's thread: src/threads.cpp's `work`, its lock a step that waits.
struct work_of_first {
  bool locked = false;
  bool asked = false;
  void* waits = nullptr;
  void (*wake)(void*) noexcept = nullptr;
  void lock() {
    model::step();
    while (locked)
      model::spin_pause();
    locked = true;
  }
  void unlock() {
    locked = false;
    ++model::memory_changes;
    model::step();
  }
  void ask() {
    lock();
    asked = true;
    if (wake != nullptr)
      wake(waits);
    unlock();
  }
};
work_of_first* the_work = nullptr; // null when nobody asks in a scenario
const void* the_thread = nullptr;  // what A::thread() says

template <bool Tso>
struct policy {
  template <class T>
  using atomic = word<T, Tso>;
  static void fence() {
    const model::around a;
    model::drain_stores();
  }
  static const void* thread() noexcept { return the_thread; }
  template <class V>
  static void wait(const word<V, Tso>& what, V old) {
    what.wait(old);
  }
  template <class V>
  static void notify_all(word<V, Tso>& what) {
    what.notify_all();
  }
  class waiting {
  public:
    waiting(void* on, void (*wake)(void*) noexcept) : in_(the_work) {
      if (in_ == nullptr)
        return;
      in_->lock();
      in_->waits = on;
      in_->wake = wake;
      in_->unlock();
    }
    waiting(const waiting&) = delete;
    waiting& operator=(const waiting&) = delete;
    ~waiting() {
      if (in_ == nullptr)
        return;
      in_->lock();
      in_->wake = nullptr;
      in_->unlock();
    }
    [[nodiscard]] bool asked_to_stop() const {
      const model::around a;
      return in_ != nullptr && in_->asked;
    }
    [[nodiscard]] static bool never_asked() { return false; }

  private:
    work_of_first* in_;
  };
};

// A doorbell that counts, and that the loop may take away.
struct counted_bell {
  bool gone = false;
  int rings = 0;
  void ring() {
    const model::around a;
    model::drain_stores();
    misused |= gone;
    ++rings;
    ++model::memory_changes;
  }
  bool take() {
    const model::around a;
    return std::exchange(rings, 0) != 0;
  }
};

struct scenario {
  std::array<int, 2> values{2, 1}; // of each sender; the box holds two
  int receives = 99;               // the box goes after so many, or at the end
  bool second_tries = false;       // the second sender uses try_send
  bool first_fails = false;        // the first one fails after its values
  bool asks_first = false;         // the loop never receives, and asks the first one to stop
};

template <bool Tso>
struct state {
  using mail = sync::detail::mail<int, 2, counted_bell, policy<Tso>>;
  mail* shared = nullptr;
  std::unique_ptr<counted_bell> bell = std::make_unique<counted_bell>();
  work_of_first first{};
  fault failure{};
  bool first_sent = false; // the first sender sends nothing more
  std::array<int, 2> sent{};
  std::array<int, 2> got{};
  bool in_order = true;
  bool ended = false;
  int heard_failure_after = -1; // values of the first sender that came before its failure
  bool rang_for_nothing = false;
};

template <bool Tso>
void sends(state<Tso>& all, std::size_t who, const scenario& how) {
  for (int i = 1; i <= how.values[who]; ++i) {
    int value = static_cast<int>(who) * 100 + i;
    if (who == 1 && how.second_tries)
      all.sent[who] += all.shared->try_send(value) == sync::send_outcome::sent;
    else if (all.shared->send(value))
      ++all.sent[who];
    else
      break;
  }
  if (who == 0) {
    const model::around a;
    all.first_sent = true;
    ++model::memory_changes;
  }
  if (who == 0 && how.first_fails)
    all.shared->fail(all.failure);
  all.shared->sender_ends();
}

template <bool Tso>
void receives(state<Tso>& all, const scenario& how) {
  auto& box = *all.shared;
  if (how.asks_first) {
    all.first.ask();
    while (!all.first_sent) // before the end of the box, which would let it go too
      model::spin_pause();
  }
  std::array<int, 2> last{};
  const auto due = [&] { return box.fault_due(); };
  for (int count = 0; count < how.receives && !how.asks_first;) {
    if (all.bell->take())
      box.heard();
    std::optional<int> value;
    if (!due() && !box.take(value)) {
      while (!box.sleep()) { // what the mailbox does on each ring
        while (!all.bell->take()) {
          all.rang_for_nothing |= !box.can_ring(); // it would wait for a ring that never comes
          model::spin_pause();
        }
        box.heard();
      }
      if (!due())
        box.take(value);
    }
    if (value) {
      const auto who = static_cast<std::size_t>(*value / 100);
      all.in_order &= *value % 100 > std::exchange(last[who], *value % 100);
      ++all.got[who];
      ++count;
    } else if (due()) {
      (void)box.take_fault();
      all.heard_failure_after = all.got[0];
    } else {
      all.ended = true;
      break;
    }
  }
  box.close();
  all.bell->gone = true;
  box.drop_values();
  box.let_go();
}

// CMakeLists.txt sets 1 where a sanitizer makes each schedule twenty times as long.
#ifndef VTR_PREEMPTIONS
#define VTR_PREEMPTIONS 2
#endif
constexpr int preemptions = VTR_PREEMPTIONS;

template <bool Tso>
bool holds(const scenario& how) {
  model::scheduler schedules;
  schedules.preemption_bound = preemptions;
  bool violation = false;
  misused = false;
  const std::uint64_t runs = schedules.explore(
      [&](model::scheduler& one) {
        live_words().clear();
        auto all = std::make_shared<state<Tso>>();
        the_work = how.asks_first ? &all->first : nullptr;
        the_thread = &live_words();
        all->shared = new typename state<Tso>::mail;
        all->shared->opens(*all->bell);
        the_thread = &misused; // the senders are elsewhere
        all->shared->sender_begins();
        all->shared->sender_begins();
        for (const std::size_t who : {0U, 1U})
          one.spawn([all, who, how] { sends(*all, who, how); });
        one.spawn([all, how] { receives(*all, how); });
        return [all, how] {
          if (misused || !all->in_order || all->rang_for_nothing || !live_words().empty())
            return false;
          if (how.first_fails && all->ended && all->heard_failure_after != all->sent[0])
            return false;
          return all->ended ? all->got == all->sent
                            : all->got[0] <= all->sent[0] && all->got[1] <= all->sent[1];
        };
      },
      3'000'000, &violation);
  CHECK(runs < 3'000'000); // all of them
  return !violation;
}
bool holds(const scenario& how) {
  const bool consistent = holds<false>(how);
  const bool store_order = holds<true>(how);
  CHECK(consistent);
  CHECK(store_order);
  return consistent && store_order;
}

} // namespace

TEST_CASE("sync mail: everything that two senders send is received, and then the end") {
  CHECK(holds({}));
}
TEST_CASE("sync mail: a box that goes after one value lets both senders go") {
  CHECK(holds({.values = {3, 1}, .receives = 1}));
}
TEST_CASE("sync mail: a box that goes at once lets both senders go") {
  CHECK(holds({.values = {2, 2}, .receives = 0}));
}
TEST_CASE("sync mail: a sender that waits is not lost beside one that never does") {
  CHECK(holds({.second_tries = true}));
}
TEST_CASE("sync mail: a failure comes after the values of its thread, and before the end") {
  CHECK(holds({.values = {1, 1}, .first_fails = true}));
}
TEST_CASE("sync mail: a sender that waits for room is let go when its work is to stop") {
  CHECK(holds({.values = {3, 1}, .second_tries = true, .asks_first = true}));
}
