// What a router pays per request: an origin-form target split, its path's segments
// iterated and decoded (none escaped, the common case, and one escaped), a query parameter
// found; and the less frequent operations: a whole URI parsed, normalized and resolved.
#include <array>
#include <vtr/arena/arena.hpp>
#include <vtr/bench/bench.hpp>
#include <vtr/uri/normalize.hpp>
#include <vtr/uri/percent.hpp>
#include <vtr/uri/uri.hpp>

using namespace vtr;

namespace {
constexpr std::string_view target = "/api/v1/users/12345/orders?limit=20&sort=date&page=3";
constexpr std::string_view escaped = "/files/caf%C3%A9/menu%20du%20jour.pdf";
constexpr std::string_view absolute =
    "https://user@www.example.com:8443/static/app/main.css?v=20261207#top";
alignas(alloc::arena::fast_align) std::array<std::byte, 4096> room;

// The arena each case decodes into: one over `room`, made once, rewound to its start after
// each operation, as a router rewinds a rejected route's decoding: the case measures the
// decoding, not the arena's construction and release.
struct rewound {
  alloc::arena arena{room};
  alloc::arena::position start = arena.mark();
  void next() noexcept { arena.rewind(start); }
};
} // namespace

BENCHMARK("uri: parse a 53-byte origin-form target", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(uri::parse_target(target, "GET"));
}

BENCHMARK("uri: iterate and decode a target's 5 segments, no escapes", n) {
  const std::string_view path = target.substr(0, target.find('?'));
  rewound r;
  for (std::uint64_t i = 0; i < n; ++i) {
    for (const std::string_view seg : uri::path_segments(path))
      bench::do_not_optimize(uri::decode(seg, r.arena));
    r.next();
  }
}

BENCHMARK("uri: iterate and decode 3 segments, 2 escaped", n) {
  rewound r;
  for (std::uint64_t i = 0; i < n; ++i) {
    for (const std::string_view seg : uri::path_segments(escaped))
      bench::do_not_optimize(uri::decode(seg, r.arena));
    r.next();
  }
}

BENCHMARK("uri: find the third of three query parameters", n) {
  const uri::query_params q(target.substr(target.find('?') + 1));
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(q.find("page"));
}

BENCHMARK("uri: parse a 69-byte absolute URI with every component", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(uri::parse(absolute));
}

BENCHMARK("uri: normalize a 69-byte absolute URI", n) {
  rewound r;
  for (std::uint64_t i = 0; i < n; ++i) {
    bench::do_not_optimize(uri::normalize(absolute, r.arena));
    r.next();
  }
}

BENCHMARK("uri: resolve ../../g against RFC 3986's base", n) {
  rewound r;
  for (std::uint64_t i = 0; i < n; ++i) {
    bench::do_not_optimize(uri::resolve("http://a/b/c/d;p?q", "../../g", r.arena));
    r.next();
  }
}

VTR_BENCH_MAIN
