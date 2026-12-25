// Three requests in the log of a server, each with its number in hexadecimal and the time
// that it took. Then the same time with as many digits as somebody asks for.
#include <cstdint>
#include <cstdio>
#include <vtr/charconv/floating.hpp>
#include <vtr/charconv/hex.hpp>
#include <vtr/charconv/integer.hpp>

namespace cc = vtr::charconv;

// guide: line
struct request {
  std::uint32_t id;
  const char* path;
  unsigned status;
  double milliseconds;
};

void log(const request& r) {
  std::printf("%s %s -> %u in %s ms\n", cc::hex(r.id, 8).c_str(), r.path, r.status,
              cc::fixed(r.milliseconds, 1).c_str());
}
// guide: end

// guide: typed
void with_as_many_digits(double value, const char* typed) {
  const auto places = cc::to_integer<int>(typed);
  if (places && *places >= 0 && *places <= cc::max_places)
    std::printf("%s ms\n", cc::fixed(value, *places).c_str());
  else
    std::printf("\"%s\": give a number from 0 to %d\n", typed, cc::max_places);
}
// guide: end

int main() {
  log({0x00c0ffee, "/", 200, 0.4371});
  log({0x00c0ffef, "/report", 200, 1234.55});
  log({0x00c0fff0, "/nowhere", 404, 0.02});
  with_as_many_digits(0.4371, "3");
  with_as_many_digits(0.4371, "99");
}
