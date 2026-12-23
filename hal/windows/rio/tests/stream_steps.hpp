// Reads and writes of a registered stream as steps that note how they ended, for the tests
// that look at each end by itself.
#pragma once

#include "fixtures.hpp"

#include <cstddef>
#include <span>
#include <vector>
#include <vtr/io/testing/thrown.hpp>

namespace vtr::rio::testing {

// How an operation ended.
struct ended {
  bool done = false;
  bool ok = false;
  io::error value{}; // when it ended with a value other than success
  io::testing::caught threw;
  lease got; // a read's
};
inline bool failed(const ended& e, io::testing::thrown kind, vtr::errc code) {
  return e.done && !e.ok && e.threw == io::testing::caught{kind, code};
}
inline bool is_value(const ended& e, io::error code) {
  return e.done && !e.ok && e.threw == io::testing::caught{} && e.value == code;
}

inline task<void> write(tcp_stream& s, std::span<const std::byte> bytes, ended* out,
                        io::cancel_token token = {},
                        io::write_option option = io::write_option::none) {
  try {
    const auto done = co_await s.write(bytes, option, token);
    out->ok = done.has_value();
    if (!done)
      out->value = done.error();
  } catch (const vtr::failure& e) {
    out->threw = {io::testing::kind_of(e), e.code()};
  }
  out->done = true;
}
inline task<void> read(tcp_stream& s, ended* out, io::cancel_token token = {}) {
  try {
    auto done = co_await s.read(token);
    out->ok = done.has_value();
    if (done)
      out->got = std::move(*done);
    else
      out->value = done.error();
  } catch (const vtr::failure& e) {
    out->threw = {io::testing::kind_of(e), e.code()};
  }
  out->done = true;
}

inline std::vector<std::byte> pattern(std::size_t size) {
  std::vector<std::byte> bytes(size);
  for (std::size_t i = 0; i < size; ++i)
    bytes[i] = static_cast<std::byte>(i * 131 + i / 251);
  return bytes;
}

// Two connected streams of one engine.
struct pair {
  tcp_stream left;
  tcp_stream right;
};
inline task<void> connect_pair(engine& on, stream_options options, pair* out) {
  auto [a, b] = co_await connected_pair<io::ipv4_endpoint>(on, options);
  out->left = std::move(a);
  out->right = std::move(b);
}
inline pair registered_pair(engine& on, stream_options options = {}) {
  pair made;
  REQUIRE(drive(on.owner(), connect_pair(on, options, &made)));
  return made;
}

} // namespace vtr::rio::testing
