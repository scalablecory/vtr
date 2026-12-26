// Who a server is in a test, and what its clients believe: a certificate for `server.test`,
// `*.wild.test` and 127.0.0.1, the authority that signed it, and a clock that can be moved out
// of its dates.
//
//   tls::testing::test_credentials theirs;
//   tls::testing::secure_peer peer(net, std::move(connection), theirs.who()); // the server
//   auto stream = co_await tls::connect(net, names, "server.test", port, theirs.options());
//
// The certificates are of libraries/security/tls/tests/vectors/certs.txt, which
// tools/crypto-vectors/tls_certs.py makes. The key is known to everybody: for a test alone.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>
#include <vtr/tls/connect.hpp>
#include <vtr/tls/testing/secure_peer.hpp>
#include <vtr/x509/certificate.hpp>

namespace vtr::tls::testing {

// A clock that stands where a test puts it: at first 2026-06-01, inside the dates.
struct standing_clock {
  std::uint64_t ms = 1'780'272'000'000;
  std::uint64_t unix_ms() const noexcept { return ms; }
};

namespace detail {
inline constexpr std::string_view root_hex =
    "308201943082013ba003020102021462ea6778c0662c0460c26faafc0ae2ddc57e619f300a06082a8648ce3d0403"
    "0230183116301406035504030c0d767472207465737420726f6f74301e170d3236303130313030303030305a170d"
    "3237303130313030303030305a30183116301406035504030c0d767472207465737420726f6f743059301306072a"
    "8648ce3d020106082a8648ce3d030107034200040f75e9e96a5bff7f4d75cf78cbd28ac9a3a3c1ad61166c45c0c9"
    "a94242df2c4e5f9959a8f23a77ce255ca6afc6285db374a08f2704ab106843e2db302750a50da3633061301d0603"
    "551d0e041604148878435501ac8fa7eef82b765081d2d27b4da130301f0603551d230418301680148878435501ac"
    "8fa7eef82b765081d2d27b4da130300f0603551d130101ff040530030101ff300e0603551d0f0101ff0404030201"
    "06300a06082a8648ce3d0403020347003044022046eb7c814e64dc87a34ba33288b99981b607d46ae1fd424e4db5"
    "dc889af925bc022027e9c7dd86a05cbae27fb9d6d3c4d3204aadea71614815161eb0f02a06b00a60";
inline constexpr std::string_view leaf_hex =
    "308201d330820178a0030201020214708aefd1c9e52d770d02aee8adcf0c3878ff6b63300a06082a8648ce3d0403"
    "0230183116301406035504030c0d767472207465737420726f6f74301e170d3236303130313030303030305a170d"
    "3237303130313030303030305a30163114301206035504030c0b7365727665722e746573743059301306072a8648"
    "ce3d020106082a8648ce3d03010703420004833eff8d549a09d9ad9d8606a5b452e772189ce16b8d508f9cdbfff9"
    "d5b78566e82166a00482e232b17240f728522d304d4b207d5b9e0728dd5726cb40a265bda381a130819e301d0603"
    "551d0e0416041461d8120d407cd453bfa696e91c8e020bb47c132c301f0603551d230418301680148878435501ac"
    "8fa7eef82b765081d2d27b4da130300c0603551d130101ff04023000300e0603551d0f0101ff0404030207803013"
    "0603551d25040c300a06082b0601050507030130290603551d1104223020820b7365727665722e74657374820b2a"
    "2e77696c642e7465737487047f000001300a06082a8648ce3d0403020349003046022100c84b22cc251802a5b122"
    "9be4647ff7070a0d2d67a9f48076c738cd880cae8f31022100d18f52e4491809d81f44713e84e03821690906e622"
    "1e63dcd3a449bcca602512";

inline std::vector<std::byte> bytes_of_hex(std::string_view hex) {
  const auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
  std::vector<std::byte> out(hex.size() / 2);
  for (std::size_t i = 0; i < out.size(); ++i)
    out[i] = static_cast<std::byte>(digit(hex[2 * i]) * 16 + digit(hex[2 * i + 1]));
  return out;
}
} // namespace detail

// All of it; it outlives the servers and clients that use it, and does not move.
class test_credentials {
public:
  test_credentials() = default;
  test_credentials(const test_credentials&) = delete;
  test_credentials& operator=(const test_credentials&) = delete;

  // The server, which can speak `alpn`.
  [[nodiscard]] identity who(std::span<const std::string_view> alpn = {}) const noexcept {
    return {.chain = chain_, .key = key_, .alpn = alpn};
  }
  // Clients that believe its authority, and `clock`.
  [[nodiscard]] connect_options options() noexcept {
    return {.authorities = authorities(), .clock = clock};
  }
  [[nodiscard]] std::span<const x509::certificate> authorities() const noexcept { return trusted_; }

  standing_clock clock;

private:
  static constexpr std::array<std::byte, 32> secret = [] {
    std::array<std::byte, 32> out{};
    out[30] = std::byte{0x20};
    out[31] = std::byte{0x02};
    return out;
  }();
  std::vector<std::byte> leaf_ = detail::bytes_of_hex(detail::leaf_hex);
  std::vector<std::byte> root_ = detail::bytes_of_hex(detail::root_hex);
  std::span<const std::byte> chain_[1] = {leaf_};
  signer key_ = *signer::from_private(secret);
  x509::certificate trusted_[1] = {*x509::parse_trust_anchor(root_)};
};

} // namespace vtr::tls::testing
