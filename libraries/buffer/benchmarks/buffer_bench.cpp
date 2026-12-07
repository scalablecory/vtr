#include <vtr/bench/bench.hpp>
#include <vtr/buffer/shared.hpp>

namespace {
void noop_release(void*, std::byte*) noexcept {}
} // namespace

BENCHMARK("buffer: lease create+prepend+destroy", n) {
  alignas(64) static std::byte storage[2048];
  for (std::uint64_t i = 0; i < n; ++i) {
    vtr::lease l(storage, sizeof storage, &noop_release, nullptr);
    l.clear(64);
    l.append(100);
    auto h = l.prepend(20);
    vtr::bench::do_not_optimize(h.data());
  }
}

BENCHMARK("buffer: local slice copy+destroy", n) {
  alignas(64) static std::byte storage[2048];
  vtr::lease l(storage, sizeof storage, &noop_release, nullptr);
  l.clear(64);
  l.append(100);
  auto s = vtr::share<vtr::local_count>(std::move(l));
  for (std::uint64_t i = 0; i < n; ++i) {
    auto c = s;
    vtr::bench::do_not_optimize(c);
  }
}

VTR_BENCH_MAIN
