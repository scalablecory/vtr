#pragma once
#include "error.hpp"
#include <algorithm>
#include <array>
#include <expected>
#include <span>
#include <vtr/wav/wav.hpp>
namespace wav_app {
template <class Source>
std::expected<void, error> read_exact(Source& source, std::span<std::byte> bytes) {
  while (!bytes.empty()) {
    auto n = source.read(bytes);
    if (!n)
      return std::unexpected(error::read);
    if (!*n)
      return std::unexpected(error::truncated);
    if (*n > bytes.size())
      return std::unexpected(error::read);
    bytes = bytes.subspan(*n);
  }
  return {};
}
template <class Sink>
std::expected<void, error> write_all(Sink& sink, std::span<const std::byte> bytes) {
  while (!bytes.empty()) {
    auto n = sink.write(bytes);
    if (!n || !*n || *n > bytes.size())
      return std::unexpected(error::write);
    bytes = bytes.subspan(*n);
  }
  return {};
}
// With `why`, a header that is refused leaves there what is wrong with it.
template <class Source>
std::expected<vtr::wav::reader, error> inspect(Source& source, vtr::wav::error* why = nullptr) {
  vtr::wav::reader reader;
  std::array<std::byte, 4096> scratch{};
  while (!reader.ready()) {
    auto window = std::span(scratch).first(reader.window());
    if (auto r = read_exact(source, window); !r)
      return std::unexpected(r.error());
    if (const auto fed = reader.feed(window); !fed) {
      if (why)
        *why = fed.error();
      return std::unexpected(error::malformed_wav);
    }
  }
  return reader;
}
} // namespace wav_app
