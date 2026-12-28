#include <vtr/sim/search.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <set>
#include <source_location>
#include <thread>
#include <vtr/core/panic.hpp>

namespace vtr::testing {
// The test harness asks these at a failed check: tools/testing/src/testing.cpp has the same
// lines, and nothing else ties the two together, so that neither needs the other to be built.
// Null outside a search. In one, `here()` says whether the calling thread is in a run, and
// `failed` ends that run.
struct check_taker {
  bool (*here)() noexcept;
  void (*failed)(std::string_view what, std::string_view values, std::source_location at) noexcept;
};
inline std::atomic<const check_taker*> takes_checks{nullptr};
} // namespace vtr::testing

namespace vtr::sim::detail {
namespace {

// Of the run that this thread is in, for say_the_seed; 0 on every other thread.
constinit thread_local std::uint64_t running_seed = 0;
constinit thread_local bool some_left = false; // tasks_left() was told so
void (*handler_before)(int) = SIG_DFL;         // what a search found, and puts back

// The handler of SIGABRT during a search: adds the seed to what the panic has said. It speaks
// on the thread of the runs alone, whose abort() has called it: such a handler may call the
// library, but not raise() (C17 7.14.1.1). A signal from outside comes to a thread that waits.
// When it returns, abort() ends the program.
extern "C" void say_the_seed(int signal) {
  if (running_seed != 0) {
    const auto seed = static_cast<unsigned long long>(running_seed);
    std::fprintf(stderr, "in the run of seed %llu: VTR_SEED=%llu\n%s", seed, seed,
                 some_left ? "run() was still to come, so its tasks had not ended: what they hold "
                             "is no leak.\n"
                           : "");
  }
  std::signal(signal, handler_before);
  if (handler_before != SIG_DFL && handler_before != SIG_IGN)
    handler_before(signal);
}

const char* plural(std::uint64_t n, const char* one, const char* more) {
  return n == 1 ? one : more;
}

class search_at_work final : public searching {
public:
  search_at_work(std::uint64_t seeds, run_function run, bool alone)
      : run_(std::move(run)), first_(alone ? seeds : 1), last_(seeds), alone_(alone) {}

  // Makes the runs, on a thread of its own. It does not come back from one that breaks a rule.
  // Not noexcept, nor is anything between here and the test: an exception that finds no
  // handler ends the program where it is thrown, with its text. On its way to a noexcept it
  // would destroy the test's pools below tasks that use them, and the panic of a pool would
  // hide it.
  void work() {
    for (std::uint64_t seed = first_; seed <= last_; ++seed) {
      running_seed = seed;
      some_left = false;
      run_(seed, *this);
      running_seed = 0;
    }
    report_good();
    hand_over();
  }
  // Returns when the search is over.
  found wait() {
    std::unique_lock lock(mutex_);
    changed_.wait(lock, [&] { return over_; });
    return result_;
  }

  void begin(trial& t) noexcept override {
    belongs_to(t, this);
    if (alone_)
      keep_whole_story(t);
    here = &t;
  }
  void end(trial& t) override {
    here = nullptr;
    ++result_.runs;
    kinds_.insert(kind(t));
    for (const auto& [what, came] : planned(t))
      events_[what] += came;
    const weather_seen& s = seen(t);
    result_.seen.messages += s.messages;
    result_.seen.lost += s.lost;
    result_.seen.twice += s.twice;
    result_.seen.overtaken += s.overtaken;
    result_.seen.damaged += s.damaged;
  }
  void end(test_bench& t) override {
    if (!over(t))
      break_rule(t, "the test calls run(), or its tasks run on without it");
    end(static_cast<trial&>(t));
  }

  static thread_local trial* here; // the run that this thread is in
  // check_taker's `failed`.
  static void check_failed(std::string_view what, std::string_view values,
                           std::source_location at) noexcept;

private:
  void hand_over() {
    result_.different = kinds_.size();
    std::fflush(stdout);
    const std::lock_guard lock(mutex_);
    over_ = true;
    changed_.notify_one();
  }
  [[noreturn]] void broken(trial& t, std::string rule) override {
    here = nullptr; // a second broken rule cannot come, and a check of the search's own may
    ++result_.runs;
    result_.story = told(t, rule, alone_);
    std::fputs(result_.story.c_str(), stdout);
    result_.broken_seed = t.seed();
    result_.broken_rule = std::move(rule);
    running_seed = 0;
    hand_over();
    for (;;) // the frames below this one stay
      std::this_thread::sleep_for(std::chrono::hours(1));
  }
  void report_good() const {
    const auto n = [](std::uint64_t v) { return static_cast<unsigned long long>(v); };
    if (alone_) {
      std::printf("seed %llu keeps every rule. No other was run (VTR_SEED), so this says nothing "
                  "of them.\n",
                  n(last_));
      return;
    }
    std::printf("%llu %s, no rule broken. ", n(result_.runs), plural(result_.runs, "run", "runs"));
    if (kinds_.size() == 1 && result_.runs > 1)
      std::puts("All of them were the same.");
    else
      std::printf("%llu of them %s.\n", n(kinds_.size()),
                  plural(kinds_.size(), "differs", "differ"));
    for (const auto& [what, times] : events_)
      std::printf("in %llu of them: %s\n", n(times), what.c_str());
    if (const weather_seen& s = result_.seen; s.messages != 0)
      std::printf("%llu messages: %llu lost, %llu came twice, %llu overtook another, %llu "
                  "damaged\n",
                  n(s.messages), n(s.lost), n(s.twice), n(s.overtaken), n(s.damaged));
  }

  const run_function run_;
  const std::uint64_t first_, last_;
  const bool alone_; // one seed, asked for by name
  std::set<std::uint64_t> kinds_;
  std::map<std::string, std::uint64_t> events_; // and in how many runs each came
  found result_;
  std::mutex mutex_;
  std::condition_variable changed_;
  bool over_ = false;
};
thread_local trial* search_at_work::here = nullptr;

void search_at_work::check_failed(std::string_view what, std::string_view values,
                                  std::source_location at) noexcept {
  std::string rule(what);
  if (!values.empty())
    rule.append(": ").append(values);
  if (at.line() != 0) {
    const std::string_view file = at.file_name();
    rule.append(" (").append(file.substr(file.find_last_of("/\\") + 1));
    rule.append(":").append(std::to_string(at.line())).append(")");
  }
  break_rule(*here, std::move(rule));
}
constexpr vtr::testing::check_taker taker{[] noexcept { return search_at_work::here != nullptr; },
                                          &search_at_work::check_failed};

} // namespace

void tasks_left(bool some) noexcept { some_left = some; }

found search(std::uint64_t seeds, run_function run) {
  static std::atomic<bool> under_way{false};
  if (under_way.exchange(true))
    vtr::panic("sim::search: another search is under way; one at a time");
  const char* const one = std::getenv("VTR_SEED");
  const auto work = std::make_shared<search_at_work>(
      one != nullptr ? std::strtoull(one, nullptr, 10) : seeds, std::move(run), one != nullptr);
  vtr::testing::takes_checks = &taker;
  handler_before = std::signal(SIGABRT, say_the_seed);
  std::thread thread([work] { work->work(); });
  found result = work->wait();
  if (result)
    thread.join();
  else
    thread.detach(); // it keeps `work`, and what its run refers to
  std::signal(SIGABRT, handler_before);
  vtr::testing::takes_checks = nullptr;
  under_way = false;
  return result;
}

} // namespace vtr::sim::detail
