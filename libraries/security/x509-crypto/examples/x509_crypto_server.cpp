// A server's certificates, saved to a file: would this machine believe them, for this name,
// now?
#include <chrono>
#include <fstream>
#include <iterator>
#include <print>
#include <string>
#include <vtr/core/failure.hpp>
#include <vtr/core/output.hpp>
#include <vtr/x509-crypto/chain.hpp>
#include <vtr/x509/pem.hpp>
#include <vtr/x509/system_anchors.hpp> // vtr::x509-system: Linux or Windows

namespace x509 = vtr::x509;
using namespace std::chrono;

int main(int argc, char** argv) try {
  if (argc != 3) {
    std::println(stderr, "usage: {} HOST CHAIN.pem", argv[0]);
    return 2;
  }
  std::ifstream file(argv[2], std::ios::binary);
  if (!file) {
    std::println(stderr, "cannot read {}", argv[2]);
    return 2;
  }
  const auto sent = x509::read_pem(std::string(std::istreambuf_iterator<char>(file), {}));
  if (!sent) {
    std::println(stderr, "{}:{}: {}", argv[2], sent.error().line, x509::describe(sent.error()));
    return 2;
  }

  // Not asked: whether whoever shows this chain holds its key (TLS checks that), and whether
  // a certificate was withdrawn.
  const x509::certificate_list trusted = x509::system_anchors(); // read once, at the start
  const auto now = floor<seconds>(system_clock::now());
  const auto answer = vtr::x509_crypto::verify_chain_for(argv[1], sent->encoded(), trusted, now);
  if (!answer) { // which one, counted as the server sent them, and why
    std::println("{}: certificate {}: {}", argv[1], answer.error().at + 1,
                 x509::to_string(answer.error().why));
    return vtr::end_of_output(1, 2);
  }
  std::println("{}: believed", argv[1]);
  return vtr::end_of_output(0, 2); // 2 when the answer cannot be written
} catch (const vtr::failure& e) {  // this machine has no list of whom it trusts
  std::println(stderr, "{}", e.what());
  return 2;
}
