// For which names is this certificate, and is it still good on the day that matters?
#include <chrono>
#include <fstream>
#include <iterator>
#include <print>
#include <sstream>
#include <string>
#include <string_view>
#include <vtr/x509/certificate.hpp>

namespace x509 = vtr::x509;
using namespace std::chrono;

int main(int argc, char** argv) {
  sys_seconds when = floor<seconds>(system_clock::now());
  if (argc < 2 || (argc > 2 && !(std::istringstream(argv[2]) >> parse("%F", when)))) {
    std::println(stderr, "usage: {} CERTIFICATE.der [YEAR-MONTH-DAY]", argv[0]);
    return 2;
  }
  std::ifstream file(argv[1], std::ios::binary);
  if (!file) {
    std::println(stderr, "cannot read {}", argv[1]);
    return 2;
  }
  const std::string der(std::istreambuf_iterator<char>(file), {});
  const auto cert = x509::parse(std::as_bytes(std::span(der))); // looks into `der`: keep it
  if (!cert) {
    std::println(stderr, "{}: {}", argv[1], x509::to_string(cert.error()));
    return 2;
  }

  x509::for_each_name(cert->san, [](const x509::general_name& name) {
    if (name.type == x509::name_type::dns_name)
      std::println("for {}", std::string_view(reinterpret_cast<const char*>(name.value.data()),
                                              name.value.size()));
    return true; // the next one, too
  });
  const sys_seconds from{seconds(cert->not_before)}, until{seconds(cert->not_after)};
  std::println("good from {:%F} until {:%F %T} UTC", from, until);
  const bool good = from <= when && when <= until;
  std::println("on {:%F %T}: {}", when, good ? "still good" : "NOT GOOD");
  return good ? 0 : 1;
}
