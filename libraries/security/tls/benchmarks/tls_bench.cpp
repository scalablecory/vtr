// Record seal and open of a full 16 KiB record with each suite (the portable AES path:
// the default cpu_features), and the parse of RFC 8448's ClientHello.
#include <cstddef>
#include <vtr/bench/bench.hpp>
#include <vtr/tls/handshake.hpp>
#include <vtr/tls/record.hpp>

using namespace vtr;
using namespace vtr::tls;

namespace {

std::byte record_buf[max_record + 64];
std::byte opened_buf[max_record + 64];

template <class S>
std::array<std::byte, S::hash::digest_size> secret_for() {
  std::array<std::byte, S::hash::digest_size> s{};
  for (std::size_t i = 0; i < s.size(); ++i)
    s[i] = static_cast<std::byte>(i);
  return s;
}

// The smoke run (ctest, debug builds, portable AES) does a few records of the measured
// size instead of 1000: the record size stays 16 KiB, only the count shrinks.
std::uint64_t smoke_iterations(std::uint64_t n) {
  return bench::size<std::uint64_t>(n < 4 ? n : 4, n);
}

template <class S>
void seal_loop(std::uint64_t n) {
  const auto sec = secret_for<S>();
  record_protection<S> tx(sec);
  n = smoke_iterations(n);
  for (std::uint64_t i = 0; i < n; ++i) {
    record_buf[10] = static_cast<std::byte>(i);
    bench::do_not_optimize(tx.seal(content_type::application_data,
                                   std::span(record_buf).subspan(5, max_plaintext), 0, record_buf));
  }
}

template <class S>
void open_loop(std::uint64_t n) {
  const auto sec = secret_for<S>();
  record_protection<S> tx(sec), rx(sec);
  const auto size = record_protection<S>::sealed_size(max_plaintext);
  n = smoke_iterations(n);
  for (std::uint64_t i = 0; i < n; ++i) {
    // Each open needs a record sealed at its sequence number: seal outside the measured
    // work would need a queue; sealing too is the honest round-trip cost, so the open
    // benchmark reports seal + open and the seal benchmark seal alone.
    (void)tx.seal(content_type::application_data, std::span(opened_buf).subspan(5, max_plaintext),
                  0, opened_buf);
    receive_rules rules;
    bench::do_not_optimize(rx.open(std::span(opened_buf).first(size), rules));
  }
}

} // namespace

BENCHMARK("tls: seal 16 KiB record, aes-128-gcm (portable)", n) {
  seal_loop<aes_128_gcm_sha256>(n);
}
BENCHMARK("tls: seal 16 KiB record, aes-256-gcm (portable)", n) {
  seal_loop<aes_256_gcm_sha384>(n);
}
BENCHMARK("tls: seal 16 KiB record, chacha20-poly1305", n) {
  seal_loop<chacha20_poly1305_sha256>(n);
}
BENCHMARK("tls: seal+open 16 KiB record, aes-128-gcm (portable)", n) {
  open_loop<aes_128_gcm_sha256>(n);
}
BENCHMARK("tls: seal+open 16 KiB record, aes-256-gcm (portable)", n) {
  open_loop<aes_256_gcm_sha384>(n);
}
BENCHMARK("tls: seal+open 16 KiB record, chacha20-poly1305", n) {
  open_loop<chacha20_poly1305_sha256>(n);
}

VTR_BENCH_MAIN
