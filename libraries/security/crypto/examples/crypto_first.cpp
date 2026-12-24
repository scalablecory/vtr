// Did the download arrive as it was sent? Prints a file's SHA-256, and compares it with the
// one that the publisher gives.
#include <algorithm>
#include <cctype>
#include <format>
#include <fstream>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/crypto/sha2.hpp>

int main(int argc, char** argv) {
  if (argc < 2) {
    std::println(stderr, "usage: {} FILE [SHA-256]", argv[0]);
    return 2;
  }
  std::ifstream file(argv[1], std::ios::binary);
  vtr::crypto::sha256 hash;
  std::vector<char> piece(65536);
  while (file.read(piece.data(), std::ssize(piece)) || file.gcount() > 0)
    hash.update(std::as_bytes(std::span(piece).first(static_cast<std::size_t>(file.gcount()))));
  if (!file.eof()) { // a file that is not there, or a disk that fails
    std::println(stderr, "cannot read {}", argv[1]);
    return 2;
  }

  std::string digits;
  for (const std::byte b : hash.finish())
    digits += std::format("{:02x}", std::to_integer<int>(b));
  std::println("{}", digits);
  if (argc < 3)
    return 0;
  const auto small = [](unsigned char c) { return static_cast<char>(std::tolower(c)); };
  const bool same = std::ranges::equal(digits, std::string_view(argv[2]), {}, {}, small);
  std::println("{}", same ? "as published" : "NOT AS PUBLISHED: do not use it");
  return same ? 0 : 1;
}
