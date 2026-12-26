// web::client when the machine runs out of memory or sockets at any step: it says so at once,
// and the next request works. This program's pages come from the test, which can refuse them.
#include <arpa/inet.h>
#include <chrono>
#include <cstdlib>
#include <fcntl.h>
#include <string>
#include <string_view>
#include <sys/resource.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>
#include <vtr/allocators/pages.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/client.hpp>

using namespace vtr;

namespace {
bool refuses = false;
}

namespace vtr::alloc {
void* take_system_chunks(std::size_t bytes, std::size_t align) noexcept {
  return refuses ? nullptr : std::aligned_alloc(align, bytes);
}
void give_system_chunks(void* chunks, std::size_t) noexcept { std::free(chunks); }
} // namespace vtr::alloc

namespace {

// A server on a thread of its own that takes none of vtr's memory: it answers what comes.
class plain_server {
public:
  plain_server() : door_(::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0)) {
    sockaddr_in at{};
    at.sin_family = AF_INET;
    at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t size = sizeof(at);
    REQUIRE(::bind(door_, reinterpret_cast<sockaddr*>(&at), size) == 0);
    REQUIRE(::listen(door_, 16) == 0);
    ::getsockname(door_, reinterpret_cast<sockaddr*>(&at), &size);
    address = "http://127.0.0.1:" + std::to_string(ntohs(at.sin_port)) + "/";
    thread_ = std::thread([door = door_] { serve(door); });
  }
  ~plain_server() {
    ::shutdown(door_, SHUT_RDWR);
    thread_.join();
    ::close(door_);
  }
  plain_server(const plain_server&) = delete;
  plain_server& operator=(const plain_server&) = delete;
  std::string address;

private:
  static void serve(int door) {
    constexpr std::string_view said = "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n"
                                      "Connection: close\r\n\r\nhello";
    while (true) {
      const int client = ::accept(door, nullptr, nullptr);
      if (client < 0)
        return;
      char heard[4096];
      if (::recv(client, heard, sizeof(heard), 0) > 0)
        (void)::send(client, said.data(), said.size(), MSG_NOSIGNAL);
      ::close(client);
    }
  }
  int door_;
  std::thread thread_;
};

// Until it goes there are no pages, and in the pool no block of `size` bytes. It still has those
// of other sizes that it had.
class little_memory {
  static constexpr std::size_t page = 4096;

public:
  explicit little_memory(std::size_t size) : size_(size) {
    refuses = true;
    take(pages_, [] { return alloc::pages::allocate(page); });
    take(blocks_, [size] { return alloc::default_pool::allocate(size); });
  }
  ~little_memory() {
    refuses = false;
    for (void* const one : blocks_)
      alloc::default_pool::deallocate(one, size_);
    for (void* const one : pages_)
      alloc::pages::deallocate(one, page);
  }
  little_memory(const little_memory&) = delete;
  little_memory& operator=(const little_memory&) = delete;

private:
  static void take(std::vector<void*>& all, auto next) {
    while (void* const one = next()) {
      REQUIRE(all.size() < 100'000);
      all.push_back(one);
    }
  }
  std::size_t size_;
  std::vector<void*> pages_, blocks_;
};

// Every descriptor of this process, until it goes.
class all_descriptors {
public:
  all_descriptors() {
    ::getrlimit(RLIMIT_NOFILE, &before_);
    rlimit few = before_;
    few.rlim_cur = 64;
    ::setrlimit(RLIMIT_NOFILE, &few);
    for (int one = 0; (one = ::open("/dev/null", O_RDONLY | O_CLOEXEC)) >= 0;)
      taken_.push_back(one);
  }
  ~all_descriptors() {
    for (const int one : taken_)
      ::close(one);
    ::setrlimit(RLIMIT_NOFILE, &before_);
  }
  all_descriptors(const all_descriptors&) = delete;
  all_descriptors& operator=(const all_descriptors&) = delete;

private:
  rlimit before_{};
  std::vector<int> taken_;
};

task<std::string> get(auto& web, std::string_view address) {
  try {
    auto page = co_await web.get(address, {.within = time::seconds(5)});
    const std::string_view text = co_await page.text();
    co_return std::string(text);
  } catch (const vtr::failure& e) {
    if (e.is(web::error::no_memory))
      co_return "no memory";
    co_return e.is(vtr::errc::no_space) ? "no memory to start" : e.what();
  } catch (const std::bad_alloc&) {
    co_return "bad_alloc";
  }
}

} // namespace

TEST_CASE("web client: no memory at any step is told at once, and the next request works") {
  const plain_server server;
  int refused = 0, answered = 0;
  const auto start = std::chrono::steady_clock::now();
  net::run([&](auto& net) {
    return [](auto& on, std::string_view address, int& no, int& yes) -> task<void> {
      web::client web(on);
      for (std::size_t size = 32; size <= 16384; size += size / 8) {
        const std::string before = co_await get(web, address); // the pool has what it takes
        CHECK_EQ(before, "hello");
        std::string end;
        auto work = get(web, address); // this test's own frame is there already
        {
          const little_memory rest(size);
          end = co_await std::move(work);
        }
        yes += end == "hello" ? 1 : 0;
        no += end == "no memory" ? 1 : 0;
        CHECK(end == "hello" || end == "no memory" || end == "no memory to start");
      }
    }(net, server.address, refused, answered);
  });
  CHECK(refused >= 3); // it was short of memory in more than one place
  CHECK(answered >= 1);
  CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(5));
}

TEST_CASE("web client: no socket left is told at once, and the next request works") {
  const plain_server server;
  net::run([&](auto& net) {
    return [](auto& on, std::string_view address) -> task<void> {
      web::client web(on);
      CHECK_EQ(co_await get(web, address), "hello");
      std::string end;
      {
        const all_descriptors none;
        end = co_await get(web, address);
      }
      CHECK_EQ(end, "no memory");
      CHECK_EQ(co_await get(web, address), "hello");
    }(net, server.address);
  });
}
