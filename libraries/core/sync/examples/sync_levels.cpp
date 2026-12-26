// A sound thread tells a display thread how loud it is. The sound thread must never wait, so
// it leaves out a level when the display is behind.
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
vtr::sync::bell<std::binary_semaphore> bell;
int left_out = 0;

void play() {
  for (int number = 1; number <= 100'000; ++number) {
    if (!levels.try_push(level{number, 0.5f}))
      ++left_out;
    bell.ring(); // wakes the display if it sleeps
  }
  bell.close(); // silence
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

  while (levels.wait(bell)) // sleeps while there is nothing to show
    levels.drain(show);

  sound.join();
  std::printf("shown or left out: %d, in order: %s\n", shown + left_out, in_order ? "yes" : "no");
}
// guide: end
