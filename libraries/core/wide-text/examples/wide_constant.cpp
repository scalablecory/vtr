// For 75 years this was the largest prime that anybody knew: Édouard Lucas found it by hand,
// in 1876. A compiler takes no literal of 39 digits, but it reads a text.
#include <cstdio>
#include <vtr/wide/text.hpp>

namespace wide = vtr::wide;

// guide: constant
constexpr auto lucas = wide::from_text<wide::Int<192>>("170141183460469231731687303715884105727");
static_assert(lucas == (wide::Int<192>(1) << 127) - 1); // checked while compiling

int main() { std::printf("%s\n%s\n", wide::text(*lucas).c_str(), wide::text(-*lucas).c_str()); }
// guide: end
