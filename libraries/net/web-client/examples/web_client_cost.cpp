// What a request costs in memory, over real sockets: the objects, and everything that is
// allocated until its answer is read, from the default pool, in pages, or with new.
#include <cstdio>
#include <cstdlib>
#include <new>
#include <vtr/allocators/pool.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/web/client.hpp>

using namespace vtr;

namespace {
std::size_t news = 0; // calls of operator new
}
void* operator new(std::size_t size) {
  ++news;
  if (void* memory = std::malloc(size))
    return memory;
  throw std::bad_alloc();
}
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }

namespace {

task<std::size_t> length_of(auto& web, const char* address) {
  auto page = co_await web.get(address);
  std::size_t length = 0;
  while (const auto piece = co_await page.read())
    length += piece->size();
  co_return length;
}

task<void> measure(auto& web, const char* what, const char* address) {
  const alloc::pool_stats before = alloc::default_pool::stats();
  const std::size_t news_before = news;
  const std::size_t length = co_await length_of(web, address);
  const alloc::pool_stats& after = alloc::default_pool::stats();
  std::printf("%-28s %zu bytes, %2zu blocks of the pool, %zu larger ones, %zu with new\n", what,
              length, static_cast<std::size_t>(after.allocations - before.allocations),
              static_cast<std::size_t>(after.large - before.large), news - news_before);
}

task<void> measure_all(net::system_network& net) {
  web::client web(net);
  using secure = tls::secure_stream<net::system_network::stream_type>;
  std::printf("the client: %zu bytes, an answer: %zu\n", sizeof(web), sizeof(web::answer));
  std::printf("a secure connection: %zu bytes\n", secure::memory);
  // guide: asked
  co_await measure(web, "http, a new connection:", "http://lab.example/");
  co_await measure(web, "http, the one that was kept:", "http://lab.example/");
  co_await measure(web, "https:", "https://www.lab.example/");
  // guide: end
}

} // namespace

int main() {
  net::run([](auto& net) { return measure_all(net); });
}
