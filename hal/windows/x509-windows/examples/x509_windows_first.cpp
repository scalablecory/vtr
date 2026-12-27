// Before an update service goes to a customer's PC: whom does this Windows trust for servers,
// and is the authority that signed our update server among them?
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vtr/core/failure.hpp>
#include <vtr/core/output.hpp>
#include <vtr/x509/system_anchors.hpp>

namespace x509 = vtr::x509;

int main(int argc, char** argv) try {
  const x509::certificate_list trusted = x509::system_anchors();
  std::printf("%zu authorities are trusted here for servers\n", trusted.size());
  if (argc < 2)
    return vtr::end_of_output(0, 2); // 2 when it cannot be written
  std::ifstream file(argv[1], std::ios::binary);
  if (!file) {
    std::fprintf(stderr, "cannot read %s\n", argv[1]);
    return 2;
  }
  const auto ours = x509::read_pem(std::string(std::istreambuf_iterator<char>(file), {}));
  if (!ours) {
    std::fprintf(stderr, "%s: %s\n", argv[1], x509::describe(ours.error()).data());
    return 2;
  }
  const auto is_ours = [&](const x509::certificate& known) {
    return std::ranges::equal(known.der, ours->encoded()[0]);
  };
  const x509::trusted_view all = trusted.trusted();
  if (std::ranges::any_of(all.certificates(), is_ours)) {
    std::puts("ours is one of them");
    return vtr::end_of_output(0, 2);
  }
  // Windows trusts some only for certificates from before a date.
  if (const auto at = std::ranges::find_if(all.dated(), is_ours); at != all.dated().end()) {
    using namespace std::chrono;
    const sys_seconds until{
        seconds(all.dates()[static_cast<std::size_t>(at - all.dated().begin())])};
    const year_month_day day(floor<days>(until));
    std::printf("ours is one of them, for certificates issued until %d-%02u-%02u\n",
                static_cast<int>(day.year()), static_cast<unsigned>(day.month()),
                static_cast<unsigned>(day.day()));
    return vtr::end_of_output(0, 2);
  }
  std::puts("ours is NOT among them: bring it along");
  return vtr::end_of_output(1, 2);
} catch (const vtr::failure& e) { // no list: every server would look like a false one
  std::fprintf(stderr, "%s\n", e.what());
  return 2;
}
