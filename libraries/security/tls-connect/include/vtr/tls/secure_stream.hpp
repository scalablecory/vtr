// The secure connection that tls::connect gives (vtr/tls/connect.hpp): an io::byte_stream in
// one movable object, for a protocol that is written over streams.
//
//   auto mail = co_await tls::connect(net, "imap.example", 993);
//   const auto got = co_await mail.read(vtr::lease::borrow(room));
//   ...
//   co_await mail.finish(); // a goodbye, and the server's
//
// Its reads and writes are those of tls::stream (vtr/tls_stream/stream.hpp), which says what
// they throw: a server that hangs up without a goodbye is `connection_reset`, and not an end.
//
// Memory: one block of pages for each connection (`secure_stream::memory`), taken when it is
// made and given back when it goes, with every buffer, key and record in it. A stream that goes
// away hangs up. What the system still sends then ends by itself within a second, and the block
// goes with it: the program waits for nothing, and its network outlives that.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/time/time.hpp>
#include <vtr/tls/detail/secure_block.hpp>
#include <vtr/tls/provider.hpp>

namespace vtr::tls {

// A TLS 1.3 connection over a `Stream`. One read and one write at a time, which end before it
// goes. An object that was moved from can only be destroyed or assigned to. `Provider` has the
// ciphers and the key exchanges that it can agree on (vtr/tls/provider.hpp).
template <io::converted_stream Stream, tls_provider Provider = default_provider>
class secure_stream {
public:
  // The bytes of one connection, but for the frames of the calls that wait.
  static constexpr std::size_t memory = sizeof(detail::secure_block<Stream, Provider>);

  // For tls::over, which has shaken hands.
  explicit secure_stream(detail::block_owner<Stream, Provider> made) noexcept
      : block_(std::move(made)) {}

  auto read(vtr::lease buffer, io::cancel_token stop = {}) {
    return block_->state().read(std::move(buffer), stop);
  }
  auto write(vtr::lease buffer, io::cancel_token stop = {},
             io::write_option option = io::write_option::none) {
    if (option == io::write_option::flush_and_shutdown_write)
      block_->let_goodbye_out();
    return block_->state().write(std::move(buffer), stop, option);
  }
  // Says goodbye (close_notify) after what was written: this side sends no more, and can still
  // read. Throws: as tls::stream_state::shutdown_write.
  void shutdown_write() {
    block_->state().shutdown_write();
    block_->let_goodbye_out();
  }
  // Hangs up. Reads and writes throw from here on.
  void close() noexcept { block_->state().close(); }
  void abort() noexcept
    requires io::abortable_stream<Stream>
  {
    block_->state().abort();
  }

  // Says goodbye, waits for the server's for `within` at most, and hangs up. What the server
  // still says before is dropped. Throws: as shutdown_write.
  task<void> finish(time::duration within = time::seconds(5)) {
    return detail::finish(*block_, within);
  }

  // What the server chose of `connect_options::alpn`; empty when it chose none.
  [[nodiscard]] std::string_view alpn() const noexcept { return block_->client().alpn(); }
  // The last second in which the server's certificate is good, since 1970. It was checked when
  // the connection was made: whoever keeps one for later use looks at this again.
  [[nodiscard]] std::int64_t certificate_ends() const noexcept { return block_->checks().ends(); }
  // The server's address, for a stream that knows it.
  [[nodiscard]] auto peer_endpoint() const noexcept
    requires requires(const Stream& below) { below.peer_endpoint(); }
  {
    return std::as_const(block_->state().transport()).peer_endpoint();
  }

private:
  detail::block_owner<Stream, Provider> block_;
};

} // namespace vtr::tls
