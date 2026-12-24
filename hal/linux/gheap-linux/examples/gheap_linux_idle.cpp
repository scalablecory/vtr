// A server that sleeps until a request comes, and gives memory back to Linux before it sleeps.
#include <chrono>
#include <cstdio>
#include <poll.h>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>
#include <vtr/allocators/std_adapter.hpp>
#include <vtr/gheap/linux.hpp>

using heap = vtr::gheap::general_heap;
template <class T>
using on_heap = vtr::alloc::std_allocator<T, heap>;
using text = std::basic_string<char, std::char_traits<char>, on_heap<char>>;
using book = std::vector<text, on_heap<text>>;

void show(const char* when) {
  const auto memory = heap::stats().store;
  std::printf("%-15s %3zu MiB\n", when, (memory.held - memory.returned) >> 20);
}

// guide: idle
// Gives a little back, and says how long poll() may sleep, in milliseconds.
int before_sleeping() {
  switch (heap::collect()) {
  case vtr::gheap::more::now:
    return 0; // look for requests, and come back
  case vtr::gheap::more::later:
    return 1000;
  case vtr::gheap::more::none:
    break;
  }
  return -1; // until a request comes
}

void serve(int requests) {
  book document;
  pollfd next{.fd = requests, .events = POLLIN, .revents = 0};
  for (;;) {
    if (::poll(&next, 1, before_sleeping()) == 0)
      continue; // nobody came
    char request = 0;
    if (::read(requests, &request, 1) != 1)
      return;
    if (request == 'o') // open: 100,000 paragraphs
      for (int i = 0; i < 100'000; ++i)
        document.emplace_back(100 + i * 7 % 3901, '.');
    else                 // close
      document = book(); // clear() would keep the vector's own memory
    show(request == 'o' ? "opened:" : "closed:");
  }
}
// guide: end

int main() {
  using namespace std::chrono_literals;
  int ends[2];
  if (::pipe(ends) != 0)
    return 1;
  std::jthread user([out = ends[1]] {
    if (::write(out, "o", 1) == 1)
      std::this_thread::sleep_for(100ms);
    if (::write(out, "c", 1) == 1)
      std::this_thread::sleep_for(4s);
    ::close(out);
  });
  serve(ends[0]);
  show("a moment later:");
}
