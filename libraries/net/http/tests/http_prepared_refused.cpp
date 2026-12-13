// Compile-fail tests (http_prepared_refused_*): each case must not compile, and the
// diagnostic must be prepare's static_assert, not some other error.
#include <array>
#include <vtr/http/prepared.hpp>

using vtr::http::field;

#if VTR_CASE == 1 // a name that is not a token
constexpr auto bad = vtr::http::prepare([] { return std::array{field{"Bad Name", "x"}}; });
#elif VTR_CASE == 2 // a field the connection owns
constexpr auto bad = vtr::http::prepare([] { return std::array{field{"Content-Length", "1"}}; });
#elif VTR_CASE == 3 // content metadata on a response without content
constexpr auto bad =
    vtr::http::prepare_response<304>([] { return std::array{field{"Content-Type", "a/b"}}; });
#elif VTR_CASE == 4 // CR in a value
constexpr auto bad = vtr::http::prepare([] { return std::array{field{"X", "a\rb"}}; });
#else               // the control: a valid set compiles
constexpr auto good = vtr::http::prepare([] { return std::array{field{"X", "1"}}; });
static_assert(good.count == 1);
#endif

int main() { return 0; }
