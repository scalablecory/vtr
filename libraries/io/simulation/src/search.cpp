#include <vtr/sim/search.hpp>

#include <atomic>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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
// `failed` ends that run. `in_child()` is called in a child process of a run (panics.hpp):
// nobody waits there for a run that stays as it is.
struct check_taker {
  bool (*here)() noexcept;
  void (*failed)(std::string_view what, std::string_view values, std::source_location at) noexcept;
  void (*in_child)() noexcept;
};
inline std::atomic<const check_taker*> takes_checks{nullptr};
} // namespace vtr::testing

namespace vtr::sim::detail {
namespace {

// The run that this thread is in, for say_the_seed.
struct running {
  bool now = false; // else this thread is in none
  std::uint64_t seed = 0;
  const char* panics_add = nullptr; // add_to_panics()
};
constinit thread_local running in_run{};
constinit bool in_child_process = false; // of a run: check_taker's in_child()
void (*handler_before)(int) = SIG_DFL;   // what a search found, and puts back

// The handler of SIGABRT during a search: adds the seed to what the panic has said. It speaks
// on the thread of the runs alone, whose abort() has called it: such a handler may call the
// library, but not raise() (C17 7.14.1.1). A signal from outside comes to a thread that waits.
// When it returns, abort() ends the program. The handler from before is not called: it may be
// one of three arguments, which std::signal cannot tell.
extern "C" void say_the_seed(int signal) {
  if (in_run.now) {
    const auto seed = static_cast<unsigned long long>(in_run.seed);
    std::fprintf(stderr, "in the run of seed %llu: VTR_SEED=%llu\n%s", seed, seed,
                 in_run.panics_add != nullptr ? in_run.panics_add : "");
  }
  std::signal(signal, handler_before);
#ifdef _WIN32
  // There abort() ends with exit(3) after its one handler, and there is one kind of them: the
  // one from before is the test harness's, which gives the program's end its own status.
  if (handler_before != SIG_DFL && handler_before != SIG_IGN)
    handler_before(signal);
#endif
}

unsigned long long wide(std::uint64_t n) { return n; }

// A line of a report.
template <class... Values>
std::string line(const char* format, Values... values) {
  const int size = std::snprintf(nullptr, 0, format, values...);
  std::string text(static_cast<std::size_t>(size) + 1, '\0');
  std::snprintf(text.data(), text.size(), format, values...);
  text.pop_back();
  return text;
}

// The seed that VTR_SEED names, if it is set. What is no seed ends the program: a person asked
// for one run, and no other would be the answer.
std::optional<std::uint64_t> seed_asked_for() {
  const char* const text = std::getenv("VTR_SEED");
  if (text == nullptr)
    return std::nullopt;
  std::uint64_t seed = 0;
  const char* const end = text + std::strlen(text);
  if (const auto [rest, error] = std::from_chars(text, end, seed);
      error != std::errc{} || rest != end)
    vtr::panic(("VTR_SEED is \"" + std::string(text) +
                "\", which is no seed: it takes a number from 0 to 18446744073709551615")
                   .c_str());
  return seed;
}

class search_at_work final : public searching {
public:
  // Which seeds: 1 to `seeds`; or one that a person asked for; or a broken one once more.
  enum class kind_of : std::uint8_t { all, asked_for, again };
  search_at_work(kind_of what, std::uint64_t first, std::uint64_t count, run_function run)
      : run_(std::move(run)), first_(first), count_(count), what_(what) {}

  // Makes the runs, on a thread of its own. It does not come back from one that breaks a rule.
  // Not noexcept, nor is anything between here and the test: an exception that finds no
  // handler ends the program where it is thrown, with its text. On its way to a noexcept it
  // would destroy the test's pools below tasks that use them, and the panic of a pool would
  // hide it.
  void work() {
    for (std::uint64_t made = 0; made < count_; ++made) {
      in_run = {.now = true, .seed = first_ + made};
      run_(first_ + made, *this);
      in_run = {};
    }
    result_.different = kinds_.size();
    if (what_ != kind_of::again)
      print(what_ == kind_of::all ? good_report() : good_seed_report());
    hand_over();
  }
  void run_once(std::uint64_t seed, searching& s) const { run_(seed, s); }
  // Returns when the search is over.
  found wait() {
    std::unique_lock lock(mutex_);
    changed_.wait(lock, [&] { return over_; });
    return result_;
  }

  void begin(trial& t) noexcept override {
    belongs_to(t, this);
    if (what_ == kind_of::asked_for)
      keep_whole_story(t);
    untouched_ = kind(t);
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
    result_.seen.dropped += s.dropped;
    comparable_ |= kind(t) != untouched_;
    watch_asked_ |= watch_asked(t);
  }
  void end(test_bench& t) override {
    must_have_run(t);
    comparable_ |= turned(t); // the loop tells the times
    end(static_cast<trial&>(t));
  }

  static thread_local trial* here; // the run that this thread is in
  // check_taker's `failed`.
  static void check_failed(std::string_view what, std::string_view values,
                           std::source_location at) noexcept;

private:
  // At once, for the program may end right after the search, by a pool that the run still uses.
  void print(std::string text) {
    std::fputs(text.c_str(), stdout);
    std::fflush(stdout);
    result_.story = std::move(text);
  }
  void hand_over() {
    const std::lock_guard lock(mutex_);
    over_ = true;
    changed_.notify_one();
  }
  [[noreturn]] void broken(trial& t, std::string rule) override {
    std::string story = told(t, rule, what_ == kind_of::asked_for);
    if (in_child_process) { // its parent waits for its end
      std::fputs(story.c_str(), stderr);
      std::fflush(stderr);
      std::abort();
    }
    here = nullptr; // a second broken rule cannot come, and a check of the search's own may
    ++result_.runs;
    result_.different = kinds_.size();
    if (what_ == kind_of::again)
      result_.story = std::move(story);
    else
      print(std::move(story));
    result_.broken_seed = t.seed();
    result_.broken_rule = std::move(rule);
    in_run = {};
    hand_over();
    for (;;) // the frames below this one stay
      std::this_thread::sleep_for(std::chrono::hours(1));
  }
  [[nodiscard]] std::string good_seed_report() const {
    return line("seed %llu keeps every rule. No other was run (VTR_SEED), so this says nothing "
                "of them.\nIf a search named this seed, something outlives a run: a static, a "
                "global, what std::ref shares.\n",
                wide(first_));
  }
  [[nodiscard]] std::string good_report() const {
    std::string text =
        line("%llu %s, no rule broken.", wide(result_.runs), result_.runs == 1 ? "run" : "runs");
    if (result_.runs == 1)
      text += '\n';
    else if (!comparable_)
      text += " No message and no note tells whether they differ.\n";
    else if (kinds_.size() == 1)
      text += " All of them were the same, by their messages, notes and times.\n";
    else
      text += line(" %llu of them differ.\n", wide(kinds_.size()));
    for (const auto& [what, times] : events_)
      text += line("in %llu of them: %s\n", wide(times), what.c_str());
    if (const weather_seen& s = result_.seen; s.messages != 0 || watch_asked_) {
      text +=
          line("%llu messages: %llu lost, %llu came twice, %llu overtook another, %llu damaged",
               wide(s.messages), wide(s.lost), wide(s.twice), wide(s.overtaken), wide(s.damaged));
      if (s.dropped != 0)
        text += line(", %llu dropped where they came or before they left", wide(s.dropped));
      text += '\n';
    }
    return text;
  }

  const run_function run_;
  const std::uint64_t first_, count_;
  const kind_of what_;
  std::set<std::uint64_t> kinds_;
  std::uint64_t untouched_ = 0;                 // the kind of a run in which nothing was told
  bool comparable_ = false;                     // some run told something
  bool watch_asked_ = false;                    // some test called watch()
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
                                          &search_at_work::check_failed,
                                          [] noexcept { in_child_process = true; }};

found finish(const std::shared_ptr<search_at_work>& work) {
  std::thread thread([work] { work->work(); });
  found result = work->wait();
  if (result)
    thread.join();
  else
    thread.detach(); // it keeps `work`, and what its run refers to
  return result;
}

} // namespace

void add_to_panics(const char* text) noexcept { in_run.panics_add = text; }

found search(std::uint64_t seeds, run_function run) {
  static std::atomic<bool> under_way{false};
  if (under_way.exchange(true))
    vtr::panic("sim::search: another search is under way; one at a time");
  if (seeds == 0)
    vtr::panic("sim::search: no seed to run, so nothing would be tried");
  using enum search_at_work::kind_of;
  const std::optional<std::uint64_t> one = seed_asked_for();
  const auto work = one ? std::make_shared<search_at_work>(asked_for, *one, 1, std::move(run))
                        : std::make_shared<search_at_work>(all, 1, seeds, std::move(run));
  vtr::testing::takes_checks = &taker;
  handler_before = std::signal(SIGABRT, say_the_seed);
  found result = finish(work);
  if (!result && !one) {
    const found same = finish(std::make_shared<search_at_work>(
        again, *result.broken_seed, 1,
        [work](std::uint64_t seed, searching& s) { work->run_once(seed, s); }));
    if (same.story != result.story) {
      const std::string_view text =
          same ? "Run once more, this seed keeps every rule: something outlives a run (a static, a "
                 "global, what std::ref shares), and VTR_SEED may not show this story.\n"
               : "Run once more, this seed has another story: something outlives a run (a static, "
                 "a global, what std::ref shares), and VTR_SEED may not show this one.\n";
      std::fputs(std::string(text).c_str(), stdout);
      std::fflush(stdout);
      result.story += text;
    }
  }
  std::signal(SIGABRT, handler_before);
  vtr::testing::takes_checks = nullptr;
  under_way = false;
  return result;
}

} // namespace vtr::sim::detail
