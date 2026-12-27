// What a request costs. In memory, over real sockets: the objects, and everything that is
// allocated until its answer is read, from the default pool, in pages, or with new. In time, on
// a network that is made up, where another machine is 10 ms away and nobody has to compute.
#include <cstdio>
#include <cstdlib>
#include <new>
#include <vtr/allocators/pool.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/web/client.hpp>
#include <vtr/web/testing/server.hpp>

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

task<void> memory_of(auto& web, const char* what, const char* address) {
  const alloc::pool_stats before = alloc::default_pool::stats();
  const std::size_t news_before = news;
  const std::size_t length = co_await length_of(web, address);
  const alloc::pool_stats& after = alloc::default_pool::stats();
  std::printf("%-25s %zu bytes, %2zu blocks of the pool, %zu larger ones, %zu with new\n", what,
              length, static_cast<std::size_t>(after.allocations - before.allocations),
              static_cast<std::size_t>(after.large - before.large), news - news_before);
}

task<void> all_memory(net::system_network& net) {
  web::client web(net);
  using secure = tls::secure_stream<net::system_network::stream_type>;
  std::printf("the client: %zu bytes, an answer: %zu\n", sizeof(web), sizeof(web::answer));
  std::printf("a secure connection: %zu bytes\n", secure::memory);
  // guide: asked
  co_await memory_of(web, "http, a new connection:", "http://lab.example/");
  co_await memory_of(web, "http, the next request:", "http://lab.example/");
  co_await memory_of(web, "https, a new connection:", "https://www.lab.example/");
  co_await memory_of(web, "https, the next request:", "https://www.lab.example/");
  // guide: end
}

task<void> time_of(auto& net, auto& web, const char* what, const char* address) {
  const time::instant start = net.loop().now();
  (void)co_await length_of(web, address);
  std::printf("%-25s %lld ms\n", what,
              static_cast<long long>((net.loop().now() - start).ns / 1'000'000));
}

task<void> all_time(net::testing::made_up_network& net) {
  web::client web(net);
  std::printf("to a server that is 10 ms away:\n");
  co_await time_of(net, web, "http, a new connection:", "http://lab.example/");
  co_await time_of(net, web, "http, the next request:", "http://lab.example/");
  co_await time_of(net, web, "https, a new connection:", "https://www.lab.example/");
  co_await time_of(net, web, "https, the next request:", "https://www.lab.example/");
}

} // namespace

int main() {
  net::run([](auto& net) { return all_memory(net); });

  net::testing::made_up_network net;
  web::testing::server lab(net, "http://lab.example"), secure_lab(net, "https://www.lab.example");
  lab.answer("/", "21.5 degrees\n");
  secure_lab.answer("/", "21.5 degrees\n");
  net::run(net, all_time);
}
