// What a throw pays per frame: finding the FDE (the .eh_frame_hdr binary search over an
// image's worth of functions, and the scan an image without the table falls back to),
// computing the row at a pc, and one step to the caller.
#include <cstdint>

#include <vtr/bench/bench.hpp>
#include <vtr/unwind/frame.hpp>
#include <vtr/unwind/testing/builder.hpp>

using namespace vtr::unwind;
using vtr::unwind::testing::bytes;
using vtr::unwind::testing::eh_frame;
using vtr::unwind::testing::stack_image;

namespace {

using word = std::uint64_t;
constexpr std::size_t function_count = 4096; // about web_app_uefi's FDE count
constexpr word first = 0x400000;
constexpr word hdr_at = 0x8000;

// `function_count` frame-pointer functions of 0x100 bytes each.
struct image {
  eh_frame<word> frame{0x100000};
  bytes hdr;
  image() {
    const auto cie = frame.cie({.instructions = bytes{0x0c, 7, 8, 0x90, 1}});
    for (std::size_t i = 0; i < function_count; ++i) {
      frame.fde(cie, first + 0x100 * i, 0x100,
                bytes{0x41, 0x0e, 16, 0x86, 2, 0x43, 0x0d, 6, 0x5c, 0x0c, 7, 8});
    }
    frame.terminate();
    hdr = frame.search_table(hdr_at);
  }
  [[nodiscard]] tables<word> with_table() const {
    return {{std::span<const std::byte>(hdr.data()), hdr_at}, frame.view()};
  }
};

const image& the_image() {
  static const image built;
  return built;
}

} // namespace

BENCHMARK("unwind: find the FDE of a pc through .eh_frame_hdr (4096 functions)", n) {
  const auto tabs = the_image().with_table();
  const bounded_memory<word> memory{};
  for (std::uint64_t i = 0; i < n; ++i) {
    const word pc = first + 0x100 * ((i * 2654435761U) % function_count) + 0x20;
    auto f = find_fde(tabs, pc, memory);
    vtr::bench::do_not_optimize(f);
  }
}

BENCHMARK("unwind: find the FDE of a pc by scanning .eh_frame (4096 functions)", n) {
  const tables<word> tabs{{}, the_image().frame.view()};
  const bounded_memory<word> memory{};
  for (std::uint64_t i = 0; i < n; ++i) {
    const word pc = first + 0x100 * ((i * 2654435761U) % function_count) + 0x20;
    auto f = find_fde(tabs, pc, memory);
    vtr::bench::do_not_optimize(f);
  }
}

BENCHMARK("unwind: compute the row at a pc in a frame-pointer function body", n) {
  const auto tabs = the_image().with_table();
  const bounded_memory<word> memory{};
  const auto f = *find_fde(tabs, first + 0x20, memory);
  for (std::uint64_t i = 0; i < n; ++i) {
    auto r = compute_row<x86_64>(tabs.eh_frame, f, first + 0x20, memory);
    vtr::bench::do_not_optimize(r);
  }
}

BENCHMARK("unwind: locate a frame and step to its caller", n) {
  const auto tabs = the_image().with_table();
  stack_image<word> stack(0x7000, 4);
  stack.store(0x7000, 0x7100);                   // the caller's rbp
  stack.store(0x7008, first + 0x100 * 7 + 0x40); // the return address
  const auto memory = stack.memory();
  registers<x86_64> start;
  start.pc = first + 0x100 * 3 + 0x20;
  start.value[7] = 0x6ff0;
  start.value[6] = 0x7000;
  for (std::uint64_t i = 0; i < n; ++i) {
    cursor<x86_64, bounded_memory<word>> c(tabs, memory, start);
    auto located = c.locate();
    auto stepped = c.step();
    vtr::bench::do_not_optimize(located);
    vtr::bench::do_not_optimize(stepped);
  }
}

VTR_BENCH_MAIN
