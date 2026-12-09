// Helpers over the byte_stream concept.
//
// Each helper is a coroutine. The overloads taking vtr::use_frames first allocate its frame
// (and those of the helpers it calls) from that resource instead of the profile default.
#pragma once

#include <vtr/coro/task.hpp>
#include <vtr/io/concepts.hpp>

namespace vtr::io {

// Writes the whole active region of the lease, looping over partial writes. The lease is
// returned with its region restored on success. The option goes with every write, so it
// takes effect with the last bytes (a partial write ignores it). An empty region is still
// written once when the option is not none, so a flush or shutdown with no data happens.
template <byte_stream S>
vtr::task<completion<std::size_t>> write_all(vtr::use_frames, S& s, vtr::lease l,
                                             cancel_token t = {},
                                             write_option o = write_option::none) {
  const std::uint32_t off = l.offset(), size = l.size();
  std::size_t done = 0;
  if (size == 0 && o != write_option::none) {
    auto c = co_await s.write(std::move(l), t, o);
    if (!c.status)
      co_return completion<std::size_t>{std::unexpected(c.status.error()), std::move(c.buffer)};
    co_return completion<std::size_t>{std::size_t{0}, std::move(c.buffer)};
  }
  while (done < size) {
    auto c = co_await s.write(std::move(l), t, o);
    l = std::move(c.buffer);
    if (!c.status) {
      l.set_region(off, size);
      co_return completion<std::size_t>{std::unexpected(c.status.error()), std::move(l)};
    }
    if (*c.status == 0) {
      l.set_region(off, size);
      co_return completion<std::size_t>{std::unexpected(error::io_failure), std::move(l)};
    }
    done += *c.status;
    l.trim_front(static_cast<std::uint32_t>(*c.status));
  }
  l.set_region(off, size);
  co_return completion<std::size_t>{done, std::move(l)};
}
template <byte_stream S>
vtr::task<completion<std::size_t>> write_all(S& s, vtr::lease l, cancel_token t = {},
                                             write_option o = write_option::none) {
  return write_all(vtr::use_frames{}, s, std::move(l), t, o);
}

// Sends the lease and gives it up: through write_owned when the stream can take ownership
// (no copy into the stream's buffer), otherwise through write_all, after which the lease
// is released here. Either way the returned lease is empty on success. The option applies
// as for write_all.
template <byte_stream S>
vtr::task<completion<std::size_t>> send_owned(vtr::use_frames f, S& s, vtr::lease l,
                                              cancel_token t = {},
                                              write_option o = write_option::none) {
  if constexpr (owned_write_stream<S>) {
    co_return co_await s.write_owned(std::move(l), t, o);
  } else {
    auto c = co_await write_all(f, s, std::move(l), t, o);
    if (c.status)
      c.buffer.reset();
    co_return c;
  }
}
template <byte_stream S>
vtr::task<completion<std::size_t>> send_owned(S& s, vtr::lease l, cancel_token t = {},
                                              write_option o = write_option::none) {
  return send_owned(vtr::use_frames{}, s, std::move(l), t, o);
}

} // namespace vtr::io
