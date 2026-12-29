// A request sent straight to a router's call operator, as the HTTP server would call it,
// and the response it made: no connection, no parser. The head is built by hand (method,
// target, fields, host) and the request's arena draws from a test_memory of 2 KiB pages,
// so a test can refuse every allocation (`none`: a refused page falls back to a run, so
// fail_at alone does not fail an allocation) and see what the router kept there.
#pragma once

#include <array>
#include <cstddef>
#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/arena/testing/memory.hpp>
#include <vtr/http/server.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace web_test {

// What the router answered.
struct answer {
  std::uint16_t status = 0;
  std::string body;
  std::string allow; // the Allow field's value, if any
  bool has_allow = false;
  std::string content_type;
  std::string retry_after; // the Retry-After field's value, if any
  std::string location;    // the Location field's value, if any
  bool has_location = false;
  std::string vary; // the Vary field's value, if any
  bool has_vary = false;
  std::string www_authenticate; // the WWW-Authenticate field's value, if any
  bool has_www_authenticate = false;
  const char* head = nullptr; // the prepared head's image the response uses, if any
};

struct fixture {
  static constexpr std::uint32_t buffer_size = 2048;
  using memory_t = vtr::alloc::testing::test_memory;

  fixture()
      : memory(vtr::buffer_pool::memory_required(buffer_size, 2)), pool(memory, buffer_size, 2),
        source(std::make_unique<memory_t>(nullptr, 2048)) {}

  // Sends `method target` with `fields` (and a Host of `host`) to `r`.
  template <class Router>
  answer send(Router& r, std::string_view method, std::string_view target,
              std::initializer_list<vtr::http::field> fields = {},
              std::string_view host = "example.com") {
    std::vector<vtr::http::field> f(fields);
    vtr::http::request_head head{};
    head.method = method;
    head.target = target;
    head.host = host;
    head.fields = f.data();
    head.field_count = static_cast<std::uint32_t>(f.size());
    vtr::alloc::arena arena(*source);
    vtr::http::request rq(head, {}, nullptr, arena);
    vtr::lease out = pool.try_acquire(vtr::http::response::header_room);
    answer a;
    {
      vtr::http::response rs(out);
      r(rq, rs);
      a.status = rs.status;
      a.content_type = std::string(rs.content_type);
      a.head = peek::prepared_of(rs).image.data();
      const auto bytes = out.bytes();
      a.body.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
      for (const vtr::http::field& x : extra_fields(rs))
        if (x.name == "Allow") {
          a.allow = std::string(x.value);
          a.has_allow = true;
        } else if (x.name == "Retry-After") {
          a.retry_after = std::string(x.value);
        } else if (x.name == "Location") {
          a.location = std::string(x.value);
          a.has_location = true;
        } else if (x.name == "Vary") {
          a.vary = a.has_vary ? a.vary + ", " + std::string(x.value) : std::string(x.value);
          a.has_vary = true;
        } else if (x.name == "WWW-Authenticate") {
          a.www_authenticate = std::string(x.value);
          a.has_www_authenticate = true;
        }
      used = arena.used();
      held = arena.held();
      blocks = source->live;
    }
    return a;
  }

  std::vector<std::byte> memory;
  vtr::buffer_pool pool;
  std::unique_ptr<memory_t> source; // the arenas' memory
  std::size_t used = 0;             // bytes the last request left allocated in its arena
  std::size_t held = 0;             // bytes of the blocks its arena held then
  std::size_t blocks = 0;           // the memory's blocks out then (runs and heap pages)

private:
  // The fields a handler added (added()), and its prepared set, which response_fields
  // keeps for the connection: read through a member pointer named from a derived class.
  struct peek : vtr::http::response {
    static std::span<const vtr::http::field> of(const vtr::http::response& r) { return r.added(); }
    static vtr::http::prepared_view prepared_of(const vtr::http::response& r) {
      return r.*(&peek::prepared_);
    }
  };
  static std::span<const vtr::http::field> extra_fields(const vtr::http::response& r) {
    return peek::of(r);
  }
};

} // namespace web_test
