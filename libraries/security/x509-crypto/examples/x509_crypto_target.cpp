// A bill comes with a signature. The sender's certificate has been on file for years: was
// this bill signed with its key?
#include <fstream>
#include <iterator>
#include <optional>
#include <print>
#include <string>
#include <vtr/x509-crypto/signed_by.hpp>
#include <vtr/x509/pem.hpp>

namespace x509 = vtr::x509;

// Nothing: the file cannot be read. That says nothing about the sender.
std::optional<std::string> read(const char* path) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    std::println(stderr, "cannot read {}", path);
    return std::nullopt;
  }
  return std::string(std::istreambuf_iterator<char>(file), {});
}

// The signature is what `openssl dgst -sha256 -sign key.pem bill.txt` writes.
int main(int argc, char** argv) {
  if (argc != 4) {
    std::println(stderr, "usage: {} SENDER.pem BILL SIGNATURE", argv[0]);
    return 2;
  }
  const auto pem = read(argv[1]), bill = read(argv[2]), signature = read(argv[3]);
  if (!pem || !bill || !signature)
    return 2;
  const auto on_file = x509::read_pem(*pem);
  if (!on_file) { // your own file is damaged: not the sender's fault
    std::println(stderr, "{}:{}: {}", argv[1], on_file.error().line,
                 x509::describe(on_file.error()));
    return 2;
  }
  // guide: use
  const x509::certificate& sender = on_file->certificates()[0];
  const auto answer = vtr::x509_crypto::signed_by(sender, *bill, *signature);
  std::println("{}: {}", argv[2], answer ? "signed" : vtr::x509_crypto::describe(answer.error()));
  // guide: end
  return answer ? 0 : 1;
}
