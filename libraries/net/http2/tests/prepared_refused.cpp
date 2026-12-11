// Compile-fail tests (http2_prepared_refused_*): each case must not compile, and the
// diagnostic must be prepare's static_assert, not some other error.
#include <array>
#include <vtr/http2/prepared.hpp>

using vtr::http::field;

#if VTR_CASE == 1 // a connection-specific field (RFC 9113 8.2.2)
constexpr auto bad = vtr::http2::prepare([] { return std::array{field{"Keep-Alive", "1"}}; });
#elif VTR_CASE == 2 // a field the connection writes
constexpr auto bad = vtr::http2::prepare([] { return std::array{field{"Content-Length", "1"}}; });
#elif VTR_CASE == 3 // TE (only "trailers" in a request, and never prepared)
constexpr auto bad = vtr::http2::prepare([] { return std::array{field{"TE", "trailers"}}; });
#elif VTR_CASE == 4 // a value with trailing whitespace (RFC 9113 8.2.1)
constexpr auto bad = vtr::http2::prepare([] { return std::array{field{"X", "a "}}; });
#else               // the control: a valid set compiles
constexpr auto good = vtr::http2::prepare([] { return std::array{field{"X", "1"}}; });
static_assert(good.count == 1);
#endif

int main() { return 0; }
