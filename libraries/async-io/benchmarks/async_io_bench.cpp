#include <vtr/bench/bench.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/op_table.hpp>

using namespace vtr;

namespace {
struct payload {
  int v = 0;
};
void noop(io::cancel_registration*) noexcept {}
} // namespace

BENCHMARK("async-io: op slot allocate, abandon, complete", n) {
  static io::op_table<payload, 64> ops;
  for (std::uint64_t i = 0; i < n; ++i) {
    auto* s = ops.allocate();
    const auto id = ops.id_of(*s);
    ops.abandon(*s);
    auto h = ops.complete(id, 0);
    bench::do_not_optimize(h);
  }
}

BENCHMARK("async-io: cancel register and unregister", n) {
  io::cancel_source src;
  auto tok = src.token();
  for (std::uint64_t i = 0; i < n; ++i) {
    io::cancel_registration r;
    bench::do_not_optimize(tok.register_callback(r, &noop));
  }
}

VTR_BENCH_MAIN
