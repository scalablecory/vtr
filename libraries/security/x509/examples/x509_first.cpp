// For which names are the certificates in this file, and are they still good on the day that
// matters? The file is as it lies on the disk: PEM, one certificate or a whole chain.
#include <chrono>
#include <fstream>
#include <iterator>
#include <print>
#include <sstream>
#include <string>
#include <string_view>
#include <vtr/x509/pem.hpp>

namespace x509 = vtr::x509;
using namespace std::chrono;

int main(int argc, char** argv) {
  sys_seconds when = floor<seconds>(system_clock::now());
  if (argc < 2 || (argc > 2 && !(std::istringstream(argv[2]) >> parse("%F", when)))) {
    std::println(stderr, "usage: {} CERTIFICATE.pem [YEAR-MONTH-DAY]", argv[0]);
    return 2;
  }
  std::ifstream file(argv[1], std::ios::binary);
  if (!file) {
    std::println(stderr, "cannot read {}", argv[1]);
    return 2;
  }
  const std::string text(std::istreambuf_iterator<char>(file), {});
  const auto found = x509::read_pem(text); // has its own copy: `text` may go
  if (!found) {                            // no certificate in it, or a damaged one
    std::println(stderr, "{}:{}: {}", argv[1], found.error().line, x509::describe(found.error()));
    return 2;
  }

  bool all_good = true;
  for (const x509::certificate& cert : found->certificates()) {
    for (const std::string_view name : cert.dns_names())
      std::println("for {}", name);
    const sys_seconds from{seconds(cert.not_before)}, until{seconds(cert.not_after)};
    const bool good = from <= when && when <= until;
    std::println("from {:%F} until {:%F %T} UTC: {}", from, until,
                 good ? "still good" : "NOT GOOD");
    all_good = all_good && good;
  }
  return all_good ? 0 : 1;
}
