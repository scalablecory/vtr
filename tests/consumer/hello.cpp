// A program of someone else's: it borrows memory from a pool, and one coroutine awaits another.
#include <cstdio>
#include <cstring>
#include <string_view>
#include <utility>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

using pool = vtr::paged_buffer_pool<>;

vtr::task<vtr::lease> greeting(pool& buffers) {
  constexpr std::string_view text = "hello from vtr";
  vtr::lease out = buffers.try_acquire();
  if (out)
    std::memcpy(out.append(text.size()).data(), text.data(), text.size());
  co_return std::move(out);
}

vtr::task<void> print(pool& buffers) {
  const vtr::lease line = co_await greeting(buffers);
  const auto text = line.bytes();
  std::printf("%.*s\n", static_cast<int>(text.size()), reinterpret_cast<const char*>(text.data()));
}

int main() {
  pool buffers(100); // each holds up to 100 bytes
  return vtr::start_detached(print(buffers)) ? 0 : 1;
}
