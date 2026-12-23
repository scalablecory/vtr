// The examples' credentials (tests/vectors/certs.txt, made by tools/crypto-vectors/
// tls_certs.py): a P-256 root, a leaf for server.test it signed, the leaf's key, and a
// clock inside both certificates' validity. A real composition loads its
// own and reads a real clock.
// Mirrored in libraries/security/tls/examples/credentials.hpp: change both. A copy, because
// one component's examples are not included by another.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace example {

inline constexpr std::string_view root_hex = "308201943082013ba003020102021462ea6778c0662c0460c26fa"
                                             "afc0ae2ddc57e619f300a06082a8648ce3d04030230"
                                             "183116301406035504030c0d767472207465737420726f6f74301"
                                             "e170d3236303130313030303030305a170d32373031"
                                             "30313030303030305a30183116301406035504030c0d767472207"
                                             "465737420726f6f743059301306072a8648ce3d0201"
                                             "06082a8648ce3d030107034200040f75e9e96a5bff7f4d75cf78c"
                                             "bd28ac9a3a3c1ad61166c45c0c9a94242df2c4e5f99"
                                             "59a8f23a77ce255ca6afc6285db374a08f2704ab106843e2db302"
                                             "750a50da3633061301d0603551d0e04160414887843"
                                             "5501ac8fa7eef82b765081d2d27b4da130301f0603551d2304183"
                                             "01680148878435501ac8fa7eef82b765081d2d27b4d"
                                             "a130300f0603551d130101ff040530030101ff300e0603551d0f0"
                                             "101ff040403020106300a06082a8648ce3d04030203"
                                             "47003044022046eb7c814e64dc87a34ba33288b99981b607d46ae"
                                             "1fd424e4db5dc889af925bc022027e9c7dd86a05cba"
                                             "e27fb9d6d3c4d3204aadea71614815161eb0f02a06b00a60";

inline constexpr std::string_view leaf_hex =
    "308201d330820178a0030201020214708aefd1c9e52d770d02aee8adcf0c3878ff6b63300a06082a8648ce3d040302"
    "30"
    "183116301406035504030c0d767472207465737420726f6f74301e170d3236303130313030303030305a170d323730"
    "31"
    "30313030303030305a30163114301206035504030c0b7365727665722e746573743059301306072a8648ce3d020106"
    "08"
    "2a8648ce3d03010703420004833eff8d549a09d9ad9d8606a5b452e772189ce16b8d508f9cdbfff9d5b78566e82166"
    "a0"
    "0482e232b17240f728522d304d4b207d5b9e0728dd5726cb40a265bda381a130819e301d0603551d0e0416041461d8"
    "12"
    "0d407cd453bfa696e91c8e020bb47c132c301f0603551d230418301680148878435501ac8fa7eef82b765081d2d27b"
    "4d"
    "a130300c0603551d130101ff04023000300e0603551d0f0101ff04040302078030130603551d25040c300a06082b06"
    "01"
    "050507030130290603551d1104223020820b7365727665722e74657374820b2a2e77696c642e7465737487047f0000"
    "01"
    "300a06082a8648ce3d0403020349003046022100c84b22cc251802a5b1229be4647ff7070a0d2d67a9f48076c738cd"
    "88"
    "0cae8f31022100d18f52e4491809d81f44713e84e03821690906e6221e63dcd3a449bcca602512";

inline std::vector<std::byte> unhex(std::string_view hex) {
  std::vector<std::byte> out(hex.size() / 2);
  auto nib = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
  for (std::size_t i = 0; i < out.size(); ++i)
    out[i] = static_cast<std::byte>(nib(hex[2 * i]) * 16 + nib(hex[2 * i + 1]));
  return out;
}

// The leaf's P-256 private key (a test key: never use a key like it).
inline std::array<std::byte, 32> leaf_key() {
  std::array<std::byte, 32> k{};
  k[30] = std::byte{0x20};
  k[31] = std::byte{0x02};
  return k;
}

// A clock that stands still, as tls asks for one.
struct fixed_clock {
  std::uint64_t ms = 1780272000000ull;
  std::uint64_t unix_ms() const noexcept { return ms; }
};

} // namespace example
