// A sound thread tells a display thread how loud it is. The sound thread must never wait, so
// it leaves out a level when the display is behind.
#include <atomic>
#include <cstdio>
#include <semaphore>
#include <thread>
#include <vtr/sync/rings.hpp>

// guide: threads
struct level {
  int number;
  float loudness;
};

vtr::sync::spsc_ring<level, 64> levels;
vtr::sync::wake_flag<> display_sleeps;
std::counting_semaphore<> bell(0);
std::atomic<bool> silence = false;
int left_out = 0;

void play() {
  for (int number = 1; number <= 100'000; ++number) {
    if (!levels.try_push(level{number, 0.5f}))
      ++left_out;
    if (display_sleeps.should_ring())
      bell.release();
  }
  silence = true;
  if (display_sleeps.should_ring())
    bell.release();
}

int main() {
  std::thread sound(play);
  int shown = 0, last = 0;
  bool in_order = true;
  const auto show = [&](level&& now) noexcept {
    in_order &= now.number > last;
    last = now.number;
    ++shown;
  };

  while (!silence) {
    if (levels.drain(show) > 0)
      continue;
    display_sleeps.prepare_sleep();
    if (levels.empty() && !silence)
      bell.acquire();
    display_sleeps.awake();
  }
  sound.join();
  levels.drain(show);
  std::printf("shown or left out: %d, in order: %s\n", shown + left_out, in_order ? "yes" : "no");
}
// guide: end
