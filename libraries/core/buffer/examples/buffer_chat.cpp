// A chat server sends each message to everyone in the room. They read at different speeds,
// and the message's memory goes back when the last one has it.
#include <cstdio>
#include <cstring>
#include <deque>
#include <string>
#include <vtr/buffer/shared.hpp>

// guide: helpers
void free_message(void*, std::byte* memory) noexcept {
  std::puts("  (its memory is free again)");
  delete[] memory;
}

std::string text(const vtr::local_slice& s) {
  return {reinterpret_cast<const char*>(s.bytes().data()), s.size()};
}
// guide: end

int main() {
  // guide: share
  vtr::lease message(new std::byte[1024], 1024, &free_message, nullptr);
  message.clear(vtr::share_headroom<vtr::local_count>);
  std::memcpy(message.append(17).data(), "anna: lunch at 12", 17);

  vtr::local_slice line = vtr::share<vtr::local_count>(std::move(message));
  std::deque<vtr::local_slice> ben{line}, chris{line};
  vtr::local_slice sender = line.sub(0, 4);
  line.reset();
  // guide: end

  // guide: read
  std::printf("ben reads \"%s\"\n", text(ben.front()).c_str());
  ben.pop_front();
  std::printf("chris reads \"%s\"\n", text(chris.front()).c_str());
  chris.pop_front();
  std::printf("the name \"%s\" keeps %u bytes\n", text(sender).c_str(), sender.backing_capacity());
  sender.reset();
  // guide: end
}
