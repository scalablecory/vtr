// Declarations shared by callers.cpp, chain.cpp and driver.cpp; see callers.cpp.
#pragma once

#include <cstdint>
#include <span>
#include <vtr/http/parser.hpp>
#include <vtr/http2/hpack.hpp>
#include <vtr/tcp/tcp.hpp>

#if defined(VARIANT_EH)
#include "hpack_eh.hpp"
#include "http_head_eh.hpp"
#include "tcp_parse_eh.hpp"
#endif

namespace probe {

#if defined(VARIANT_RC)
using head_parser = vtr::http::head_parser;
using hpack_decoder = vtr::http2::hpack::decoder;
#else
using head_parser = vtr::http::eh_proto::head_parser;
using hpack_decoder = vtr::http2::hpack::eh_proto::decoder;
#endif

struct stats {
  std::uint32_t bad_tcp = 0;
};

// Defined in driver.cpp: opaque sinks, so nothing is optimized away.
[[gnu::noinline]] void note_error(int code) noexcept;
[[gnu::noinline]] void deliver(const vtr::tcp::segment& s) noexcept;

[[gnu::noinline]] int serve_head(head_parser& p, std::span<const char> in,
                                 const vtr::http::limits& lim, vtr::http::request_head& h);
[[gnu::noinline]] int on_block(hpack_decoder& d, std::span<const std::byte> block,
                               const vtr::http2::hpack::decode_output& out);
[[gnu::noinline]] void tcp_input(std::span<const std::byte> payload, vtr::io::ipv4_address src,
                                 vtr::io::ipv4_address dst, stats& st);

// chain.cpp: four non-inlined layers between the failure and its handler, synchronous
// (sync_top) and as coroutines (coro_top). Return the value, or -1 for the failure.
[[gnu::noinline]] int sync_top(std::uint32_t x);
[[gnu::noinline]] int coro_top(std::uint32_t x);

} // namespace probe
