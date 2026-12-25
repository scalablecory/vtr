// A gauge whose library knows only callbacks, read with two seconds at most.
#include <cstdio>
#include <functional>
#include <map>
#include <utility>
#include <vtr/exec/callback.hpp>
#include <vtr/exec/launch.hpp>
#include <vtr/io/within.hpp>
#include <vtr/sim/world.hpp>

using namespace vtr;

namespace {

int seconds(const exec::executor& ex) { return static_cast<int>(ex.now().ns / 1'000'000'000); }

// Stands in for somebody else's library.
class gauge {
public:
  int read_async(std::function<void(int)> on_value) {
    asked_.emplace(++last_, std::move(on_value));
    return last_;
  }
  void forget(int id) { asked_.erase(id); }
  void measured(int bar) { // answers everyone who asked
    for (const auto& [id, on_value] : std::exchange(asked_, {}))
      on_value(bar);
  }
  int waiting() const { return static_cast<int>(asked_.size()); }

private:
  std::map<int, std::function<void(int)>> asked_;
  int last_ = 0;
};

// guide: pressure
auto pressure(exec::executor& ex, gauge& tank, io::cancel_token stop) {
  return exec::callback<int>(ex, stop, [&](auto done) {
    const int id = tank.read_async([done](int bar) { done(bar); });
    return [&tank, id]() noexcept { tank.forget(id); }; // when `stop` comes first
  });
}

task<void> check(exec::executor& ex, gauge& tank) {
  const io::result<int> bar =
      co_await io::within(ex, 2_s, [&](auto stop) { return pressure(ex, tank, stop); });
  if (bar)
    std::printf("%d s: %d bar\n", seconds(ex), *bar);
  else
    std::printf("%d s: no reading, %d still asked\n", seconds(ex), tank.waiting());
}
// guide: end

task<void> measure_once(exec::executor& ex, gauge& tank) {
  co_await ex.sleep_for(1_s);
  tank.measured(210);
}

task<void> look_twice(exec::executor& ex) {
  gauge tank;
  ex.spawn(measure_once(ex, tank));
  co_await check(ex, tank);
  co_await check(ex, tank); // the gauge has nothing more to say
}

} // namespace

int main() {
  sim::world world; // a clock that jumps to what comes next
  exec::run(world, look_twice);
}
