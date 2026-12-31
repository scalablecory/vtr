// Moves the bytes of a connection between its line and a stream of the program's network: opens it
// and signs in, then reads and writes side by side until one of the two ends.
//
// Its end, and who is still there: the reader ends with the server's end, a broken message, or
// the line's token. It closes the line, which stops the writer: its write takes the same token,
// and its wait for something to send ends with the line. The writer's own failure leaves the
// reader a moment for what the server had said by then, which is the reason most often. Then the
// stream goes, and the line hears it last.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/within.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/net/network.hpp>
#include <vtr/postgres/detail/line.hpp>
#include <vtr/postgres/detail/pool.hpp>
#include <vtr/postgres/error.hpp>
#include <vtr/postgres/startup.hpp>
#include <vtr/time/time.hpp>

namespace vtr::postgres::detail {

// A server that has not let us in after this long is one that does not answer.
inline constexpr time::duration open_within = time::seconds(10);
// How long the server's last words are waited for, when nothing can be sent any more.
inline constexpr time::duration last_words_within = time::seconds(1);
// A cancel request is over after this long, whether the server took it or not.
inline constexpr time::duration cancel_within = time::seconds(5);
// Rounds of the password's derivation between two looks at the loop, some 0.1 ms.
inline constexpr std::uint32_t rounds_at_once = 256;

// send_all and read_some are mirrored in libraries/net/memcached/include/vtr/memcached/detail/
// drive.hpp: change both.
//
// Writes all of it, which leaves at the end of the loop's turn, with what other connections
// wrote in it. False when that was not possible, as far as is known by then: over TLS a later
// read or write tells of a line that broke meanwhile. So who closes the stream first waits for
// an answer to its last bytes.
template <io::byte_stream Stream>
task<bool> send_all(Stream& to, std::span<const std::byte> bytes, io::cancel_token stop) {
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): a write only reads
  auto lease = vtr::lease::borrow({const_cast<std::byte*>(bytes.data()), bytes.size()});
  lease.commit(static_cast<std::uint32_t>(bytes.size()));
  bool sent = false;
  try {
    const auto written = co_await io::write_all(to, std::move(lease), stop, io::write);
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

// The sign-in on a fresh stream. True: the server takes statements.
template <io::byte_stream Stream>
task<bool> sign_in_on(Stream& stream, exec::executor& loop, startup& begin, line& on,
                      io::cancel_token stop) {
  if (!co_await send_all(stream, begin.to_send(), stop))
    co_return false;
  while (true) {
    const auto message = on.in.next(startup::most_message);
    if (!message) {
      on.not_ready({.code = error::broken_protocol});
      co_return false;
    }
    if (message->kind == '\0') {
      const auto room = on.room();
      if (room.empty()) {
        on.not_ready({.code = error::no_memory});
        co_return false;
      }
      const std::size_t came = co_await read_some(stream, room, stop);
      if (came == 0)
        co_return false;
      on.in.came(came);
      continue;
    }
    switch (begin.take(message->kind, message->body)) {
    case startup::next::receive:
      continue;
    case startup::next::ready:
      co_return true;
    case startup::next::failed:
      on.not_ready({.code = begin.why()}, begin.words());
      co_return false;
    case startup::next::work:
      while (!begin.derive(rounds_at_once)) {
        co_await loop.yield();
        if (stop.requested())
          co_return false;
      }
      break;
    case startup::next::send:
      break;
    }
    if (!co_await send_all(stream, begin.to_send(), stop))
      co_return false;
  }
}

// A connection that takes statements, told to the line; or nothing. What went wrong is told to
// the line by who knows it, and by drive() when nobody did.
template <net::network Network>
task<std::optional<typename Network::stream_type>> open(Network& net, line& on,
                                                        io::cancel_token stop) {
  sign_in::nonce random;
  if (!net.entropy().fill(random)) {
    on.not_ready({.code = error::no_random_numbers});
    co_return std::nullopt;
  }
  auto stream = co_await net::connect(net, on.who().host, on.who().port, stop);
  if (!stream)
    co_return std::nullopt;
  startup begin(on.who().who, on.who().keys, random);
  if (!co_await sign_in_on(*stream, net.loop(), begin, on, stop))
    co_return std::nullopt;
  if (!on.ready(begin.key()))
    co_return std::nullopt;
  co_return stream;
}

// Neither of the two leaves with an exception, or with the line still open: the other one would
// go on for ever.
template <io::byte_stream Stream>
task<void> read_all(Stream& stream, line& on) {
  try {
    // What came with the sign-in's end first.
    while (on.take_messages()) {
      const auto room = on.room();
      if (room.empty())
        break;
      const std::size_t came = co_await read_some(stream, room, on.over());
      if (came == 0)
        break;
      on.in.came(came);
    }
  } catch (const failure&) { // no memory for a frame
  }
  on.close();
}

template <io::byte_stream Stream>
task<void> write_what_comes(Stream& stream, exec::executor& loop, line& on) {
  bool sent = true;
  try {
    while (sent && !on.closing()) {
      const auto bytes = on.to_send();
      if (bytes.empty()) {
        co_await on.bell.wait();
        continue;
      }
      sent = co_await send_all(stream, bytes, on.over());
      on.sent();
    }
  } catch (const failure&) { // no memory for a frame
    sent = false;
  }
  if (sent)
    co_return; // the reader has closed the line
  on.take_no_more();
  (void)co_await loop.sleep_for(last_words_within, on.over());
  on.close();
}

template <net::network Network>
task<void> use(Network& net, line& on) {
  auto stream = co_await io::within(net.loop(), open_within, on.over(),
                                    [&](io::cancel_token stop) { return open(net, on, stop); });
  if (!stream)
    co_return;
  co_await vtr::when_all(read_all(*stream, on), write_what_comes(*stream, net.loop(), on));
  stream->close();
}

// The life of a line, which is gone behind it.
template <net::network Network>
task<void> drive(Network& net, line& on) {
  opening_failure why;
  try {
    co_await use(net, on);
  } catch (const failure& thrown) {
    why = {error::nobody_answers, thrown.domain(), thrown.code(), thrown.detail(), 0};
  }
  if (on.opening())
    on.not_ready(why);
  on.ended();
}

// Asks the server, on a connection of its own, to give up what runs on this one, and waits until
// it has done that: it hangs up then. `in_doubt` is true from the first byte until then: the
// request may be acted on at any later time.
template <net::network Network>
task<void> send_cancel(Network& net, line& on, bool& in_doubt, io::cancel_token stop) {
  auto stream = co_await net::connect(net, on.who().host, on.who().port, stop);
  if (!stream)
    co_return;
  const auto message = cancel_message(*on.key());
  in_doubt = true;
  const bool sent = co_await send_all(*stream, message, stop);
  if (sent) {
    std::array<std::byte, 64> nothing;
    while (true) {
      const std::size_t came = co_await read_some(*stream, nothing, stop);
      if (came == 0)
        break;
    }
    in_doubt = stop.requested();
  }
  stream->close();
}
template <net::network Network>
task<void> drive_cancel(Network& net, line& on) {
  bool in_doubt = false;
  try {
    (void)co_await io::within(net.loop(), cancel_within, on.over(), [&](io::cancel_token stop) {
      return send_cancel(net, on, in_doubt, stop);
    });
  } catch (const failure&) { // without a connection the statement runs on, and the line ends later
  }
  on.cancel_ended(in_doubt);
}

// What the pool asks of a network of this type.
template <net::network Network>
network_calls calls_of(Network& net) noexcept {
  return {
      .net = &net,
      .random = [](void* of, std::span<std::byte> out) noexcept -> bool {
        return static_cast<Network*>(of)->entropy().fill(out);
      },
      .open = [](void* of, line& on) noexcept -> bool {
        try {
          return start_detached(drive(*static_cast<Network*>(of), on), nullptr, "postgres");
        } catch (const failure&) { // no memory for its frame
          return false;
        }
      },
      .cancel = [](void* of, line& on) noexcept -> bool {
        try {
          return start_detached(drive_cancel(*static_cast<Network*>(of), on), nullptr,
                                "postgres: cancel");
        } catch (const failure&) {
          return false;
        }
      },
  };
}

} // namespace vtr::postgres::detail
