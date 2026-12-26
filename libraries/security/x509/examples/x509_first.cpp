// For which names are the certificates in this file, and are they still good on the day that
// matters? The file is as it lies on the disk: PEM, one certificate or a whole chain.
#include <chrono>
#include <cstdio>
#include <fstream>
#include <print>
#include <sstream>
#include <string_view>
#include <vtr/x509/pem.hpp>

namespace x509 = vtr::x509;
using namespace std::chrono;

int main(int argc, char** argv) {
  sys_seconds when = floor<seconds>(system_clock::now());
  std::istringstream day(argc == 3 ? argv[2] : "");
  if (argc == 3)
    day >> parse("%F", when);
  if (argc < 2 || argc > 3 || !day || day.peek() != EOF) {
    std::println(stderr, "usage: {} CERTIFICATE.pem [YEAR-MONTH-DAY]", argv[0]);
    return 2;
  }
  std::ostringstream text;
  if (!(text << std::ifstream(argv[1], std::ios::binary).rdbuf())) {
    std::println(stderr, "cannot read {}, or it is empty", argv[1]);
    return 2;
  }
  const auto found = x509::read_pem(text.str()); // has its own copy
  if (!found) {                                  // no certificate in it, or a damaged one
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
  if (std::fflush(stdout) != 0) { // a full disk, behind a > on the command line
    std::println(stderr, "the answer cannot be written");
    return 2;
  }
  return all_good ? 0 : 1;
}
