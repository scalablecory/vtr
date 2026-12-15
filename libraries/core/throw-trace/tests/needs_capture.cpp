// throw_trace_needs_capture's program: it calls find() and is linked without
// vtr::throw-trace-capture, so its link must fail on the allocation wrap's other end.
#include <stdexcept>
#include <vtr/throw_trace/trace.hpp>

int main() {
  try {
    throw std::runtime_error("unwrapped");
  } catch (const std::exception& e) {
    return vtr::throw_trace::find(e).has_value() ? 1 : 0;
  }
}
