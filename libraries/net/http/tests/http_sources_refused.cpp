// Compile-fail tests (http_sources_refused_*): a stream with only part of the http_sources
// capability must not be served from the pools as if it had none. Case 0 has all of it and
// case 1 none, and both must compile; the others must fail with the connection's own
// diagnostic.
#include <vtr/exec/executor.hpp>
#include <vtr/http/source_stream.hpp>
#include <vtr/sim/devices.hpp>

namespace {
using namespace vtr;

struct source {
  [[nodiscard]] buffer_pool& provider() const noexcept;
  task<io::outcome<lease>> acquire(std::uint32_t headroom, io::cancel_token token);
};
struct handler {
  void operator()(const http::request&, http::response&) {}
};

struct stream : sim::legacy::stream {
#if VTR_CASE == 0 || VTR_CASE == 3 || VTR_CASE == 4
  source& http_request_source() noexcept;
#elif VTR_CASE == 5 // a signature the server does not call
  source& http_request_source(int which) noexcept;
#endif
#if VTR_CASE == 0 || VTR_CASE == 2 || VTR_CASE == 4
  source& http_response_source() noexcept;
#endif
#if VTR_CASE == 0 || VTR_CASE == 2 || VTR_CASE == 3
  http::source_state& http_source_state() noexcept;
#elif VTR_CASE == 4 // the state by value
  http::source_state http_source_state() noexcept;
#endif
};
} // namespace

// Instantiates the class, whose assertion is the diagnostic.
constexpr std::size_t used = sizeof(http::connection<stream, exec::executor, handler>);
int main() { return used == 0; }
