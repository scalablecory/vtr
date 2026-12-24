// Blocks that one thread allocates and another frees: whose heap they go back to, and who can
// give their memory back to the system.
#include <cstddef>
#include <cstdio>
#include <latch>
#include <thread>
#include <vector>
#include <vtr/gheap/linux.hpp>

using heap = vtr::gheap::general_heap;

static void show(const char* when) {
  std::printf("%-34s %3zu MiB from the system\n", when, heap::stats().store.held >> 20);
}

int main() {
  std::vector<void*> messages;
  std::latch received(1), freed(1);

  // guide: threads
  std::thread receiver([&] {
    for (int i = 0; i < 20'000; ++i)
      messages.push_back(heap::allocate(1000));
    received.count_down(); // over to the main thread, which frees them
    freed.wait();
    heap::give_back(); // this thread's heap, and what others freed to it
    show("the receiver gives back:");
  });

  received.wait();
  show("20,000 messages received:");
  for (void* const message : messages)
    heap::deallocate(message);
  heap::give_back(); // the main thread's own heap: the messages are not in it
  show("freed, the main thread gives back:");
  freed.count_down();
  receiver.join();
  // guide: end
}
