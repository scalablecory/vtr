// A backend written for a test bench: interrupt lines and a console that satisfy the
// machine concepts, used by a function that knows only the concepts.
#include <cstdio>
#include <vtr/machine/machine.hpp>

namespace {
struct bench_sink {};
struct bench_lines {
  [[nodiscard]] unsigned lines() const noexcept { return 2; }
  [[nodiscard]] vtr::machine::msi_message message_for(unsigned line) const noexcept {
    return {vtr::dma_addr{0xfee00000}, 48 + line};
  }
  void set_sink(bench_sink*) noexcept {}
};
struct stdout_console {
  void write(std::string_view s) { std::fwrite(s.data(), 1, s.size(), stdout); }
};

template <vtr::machine::interrupt_lines<bench_sink> I, vtr::machine::console C>
void describe(const I& lines, C& out) {
  for (unsigned i = 0; i < lines.lines(); ++i) {
    char line[64];
    const int n = std::snprintf(line, sizeof line, "line %u: vector %u\n", i,
                                static_cast<unsigned>(lines.message_for(i).data & 0xff));
    out.write({line, static_cast<std::size_t>(n)});
  }
}
} // namespace

int main() {
  stdout_console c;
  describe(bench_lines{}, c);
  return 0;
}
