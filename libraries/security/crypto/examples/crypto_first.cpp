// Did the download arrive as it was sent? Prints a file's SHA-256, and compares it with the
// one that the publisher gives.
#include <cstdio>
#include <fstream>
#include <print>
#include <span>
#include <vector>
#include <vtr/crypto/hex.hpp>
#include <vtr/crypto/sha2.hpp>

namespace crypto = vtr::crypto;

int main(int argc, char** argv) {
  if (argc < 2) {
    std::println(stderr, "usage: {} FILE [SHA-256]", argv[0]);
    return 2;
  }
  std::ifstream file(argv[1], std::ios::binary);
  crypto::sha256 hash;
  std::vector<char> piece(65536);
  while (file.read(piece.data(), std::ssize(piece)) || file.gcount() > 0)
    hash.update(std::as_bytes(std::span(piece).first(static_cast<std::size_t>(file.gcount()))));
  if (!file.eof()) { // a file that is not there, or a disk that fails
    std::println(stderr, "cannot read {}", argv[1]);
    return 2;
  }

  const auto digest = hash.finish();
  std::println("{}", crypto::hex(digest).view());
  const bool same = argc < 3 || crypto::from_hex<32>(argv[2]) == digest;
  if (argc > 2)
    std::println("{}", same ? "as published" : "NOT AS PUBLISHED: do not use it");
  if (std::fflush(stdout) != 0) { // a full disk, behind a > on the command line
    std::println(stderr, "the answer cannot be written");
    return 2;
  }
  return same ? 0 : 1;
}
