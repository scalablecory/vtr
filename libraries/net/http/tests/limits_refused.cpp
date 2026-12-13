// Compile-fail tests (http_limits_refused_*): a limits::max_fields over max_fields_storage
// must not compile, and the diagnostic must name field_limit's refusal. Case 0, the
// largest count a head holds, must compile.
#include <vtr/http/parser.hpp>

using vtr::http::max_fields_storage;

#if VTR_CASE == 1 // one past, in a designated initializer
constexpr vtr::http::limits bad{.max_fields = max_fields_storage + 1};
#elif VTR_CASE == 2 // one past, assigned
void set(vtr::http::limits& l) { l.max_fields = max_fields_storage + 1; }
#else               // the control: the limit itself, both ways
constexpr vtr::http::limits good{.max_fields = max_fields_storage};
static_assert(good.max_fields == max_fields_storage);
void set(vtr::http::limits& l) { l.max_fields = max_fields_storage; }
#endif

int main() { return 0; }
