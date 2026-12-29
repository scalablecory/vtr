// Moves the bytes of a connection between its line and a stream of the program's network: opens
// it, then reads and writes side by side until one of the two ends, which closes the line, which
// stops the other: its read or write takes the line's token, and its wait for something to send
// ends with the line. Then the stream goes, and the line hears it last.
//
// send_all and read_some are mirrored in postgres' detail/drive.hpp: change both.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/memcached/detail/keeper.hpp>
#include <vtr/memcached/detail/line.hpp>
#include <vtr/memcached/error.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/net/network.hpp>

namespace vtr::memcached::detail {

// Writes all of it, now. False when that was not possible.
template <io::byte_stream Stream>
task<bool> send_all(Stream& to, std::span<std::byte> bytes, io::cancel_token stop) {
  auto lease = vtr::lease::borrow(bytes);
  lease.commit(static_cast<std::uint32_t>(bytes.size()));
  bool sent = false;
  try {
    const auto written =
        co_await io::write_all(to, std::move(lease), stop, io::write_option::flush);
    sent = written.status.has_value();
  } catch (const failure&) { // the connection is gone, which is all there is to know
  }
  co_return sent;
}

// Reads once; how many bytes came. 0: nothing will come any more.
template <io::byte_stream Stream>
task<std::size_t> read_some(Stream& from, std::span<std::byte> room, io::cancel_token stop) {
  std::size_t came = 0;
  try {
    const auto got = co_await from.read(vtr::lease::borrow(room), stop);
    if (got.status)
      came = *got.status;
  } catch (const failure&) { // as an end
  }
  co_return came;
}

// Neither of the two leaves with an exception, or with the line still open: the other one would
// go on for ever.
template <io::byte_stream Stream>
task<void> read_all(Stream& stream, line& on) {
  try {
    while (true) {
      const auto room = on.room();
      if (room.empty())
        break;
      const std::size_t came = co_await read_some(stream, room, on.over());
      if (came == 0 || !on.came(came))
        break;
    }
  } catch (const failure&) { // no memory for a frame
  }
  on.close(trouble::hung_up);
}
template <io::byte_stream Stream>
task<void> write_what_comes(Stream& stream, line& on) {
  try {
    while (!on.closing()) {
      const auto bytes = on.to_send();
      if (bytes.empty()) {
        (void)co_await on.bell.wait();
        on.bell.reset();
        continue;
      }
      const bool sent = co_await send_all(stream, bytes, on.over());
      on.sent();
      if (!sent)
        break;
    }
  } catch (const failure&) { // no memory for a frame
  }
  on.close(trouble::hung_up);
}

// Of its own, so that what the search for the server needs is gone when the connection is there.
template <net::network Network>
task<std::optional<typename Network::stream_type>> open(Network& net, line& on) {
  auto names = net.resolver();
  auto stream = co_await net::connect(net, names, on.where().host(), on.where().port, on.over());
  if (!stream)
    co_return std::nullopt;
  co_return std::move(*stream);
}
template <net::network Network>
task<void> use(Network& net, line& on) {
  auto stream = co_await open(net, on);
  if (!stream)
    co_return;
  on.opened();
  co_await vtr::when_all(read_all(*stream, on), write_what_comes(*stream, on));
  stream->close();
}

// The life of a line, which is gone behind it.
template <net::network Network>
task<void> drive(Network& net, line& on) {
  bool no_memory = false;
  try {
    co_await use(net, on);
  } catch (const out_of_space&) {
    no_memory = true;
  } catch (const failure&) { // there is no way to the server
  }
  on.close(no_memory ? trouble::no_memory : trouble::nobody_answers);
  on.ended();
}

// What the keeper asks of a network of this type.
template <net::network Network>
network_calls calls_of(Network& net) noexcept {
  network_calls out{.net = &net,
                    .open = [](void* of, line& on) noexcept -> bool {
                      try {
                        return start_detached(drive(*static_cast<Network*>(of), on), nullptr,
                                              "memcached");
                      } catch (const failure&) { // no memory for its frame
                        return false;
                      }
                    },
                    .tell = nullptr};
  if constexpr (requires { net.tell(std::string_view()); }) {
    out.tell = [](void* of, std::string_view line) noexcept {
      static_cast<Network*>(of)->tell(line);
    };
    // Each core has a cache of its own, and would say the same.
    if constexpr (requires { net.core().first(); })
      if (!net.core().first())
        out.tell = nullptr;
  }
  return out;
}

} // namespace vtr::memcached::detail
