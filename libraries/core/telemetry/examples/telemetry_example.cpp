// telemetry: named counters dumped as "<group>.<name> <value>" lines through a sink the
// caller chooses (stderr here, the serial console on bare metal).
#include <cstdio>
#include <vtr/telemetry/counters.hpp>

namespace {
void to_stdout(void*, std::string_view s) noexcept { std::fwrite(s.data(), 1, s.size(), stdout); }
} // namespace

int main() {
  std::uint64_t requests = 1234, drops = 0;
  const vtr::telemetry::counter c[] = {{"requests", requests}, {"drops", drops}};
  vtr::telemetry::dump("http", c, to_stdout, nullptr);
  return 0;
}
