// Lines ended by CR LF that arrived in three buffers, one cut inside a line and one between
// a CR and its LF, parsed by a small kernel (vtr/parse/testing/lines.hpp): each buffer
// with pointers, each seam with the seam iterator. Prints what it saw and exits 0 when the
// lines and the seam iterator's work are as expected.
#include <cstdio>
#include <span>
#include <string_view>
#include <vtr/parse/seam.hpp>
#include <vtr/parse/testing/lines.hpp>

int main() {
  constexpr std::string_view first = "first line\r\nsecond li";
  constexpr std::string_view second = "ne\r";
  constexpr std::string_view third = "\nthird\r\n";
  const std::span<const char> buffers[] = {first, second, third};

  vtr::parse::testing::line_kernel kernel;
  vtr::parse::testing::line_counter sink;
  vtr::parse::position at;
  const vtr::parse::status s = vtr::parse::run_segments(kernel, buffers, sink, at);
  std::printf("%zu lines, %zu bytes in %zu pieces; %zu pointer runs, %zu seam runs over %zu "
              "bytes\n",
              sink.lines, sink.bytes, sink.pieces, kernel.pointer_runs, kernel.seam_runs,
              kernel.seam_bytes);
  // The seam iterator ran once, over the CR LF split between the second and third buffers.
  return s == vtr::parse::status::need_more && sink.lines == 3 && sink.bytes == 26 &&
                 kernel.seam_runs == 1 && kernel.seam_bytes == 2
             ? 0
             : 1;
}
