// Helpers over the byte_stream concept.
//
// Each helper is a coroutine. The overloads taking `std::allocator_arg, a` first allocate
// its frame (and those of the helpers it calls) from `a`, any allocator of the family
// (decision 0040), instead of the default pool.
#pragma once

#include <cstddef>
#include <tuple>   // std::allocator_arg
#include <utility> // std::move
#include <vtr/coro/task.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/gather.hpp>

namespace vtr::io {

// Writes the whole active region of the lease, looping over partial writes. The lease is
// returned with its region restored on success. The mode goes with every write, so it
// takes effect with the last bytes (a partial write ignores it). An empty region is still
// written once when the mode is not io::write, so a flush or shutdown with no data happens. One
// with io::write writes nothing, and so releases nothing: what was given with io::more before it
// still waits. A caller whose last piece may be empty gives the piece before it with io::write.
template <byte_stream S, vtr::frame_allocator_source A>
vtr::task<completion<std::size_t>> write_all(std::allocator_arg_t, A&, S& s, vtr::lease l,
                                             cancel_token t = {}, write_mode mode = io::write) {
  const std::uint32_t off = l.offset(), size = l.size();
  std::size_t done = 0;
  if (size == 0 && mode != io::write) {
    auto c = co_await s.write(std::move(l), t, mode);
    if (!c.status)
      co_return completion<std::size_t>{std::unexpected(c.status.error()), std::move(c.buffer)};
    co_return completion<std::size_t>{std::size_t{0}, std::move(c.buffer)};
  }
  while (done < size) {
    auto c = co_await s.write(std::move(l), t, mode);
    l = std::move(c.buffer);
    if (!c.status) {
      if (!l.empty()) // io::legacy_stream returns a failure's lease empty (legacy.hpp)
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
                                             write_mode mode = io::write) {
  return write_all(std::allocator_arg, vtr::default_frames, s, std::move(l), t, mode);
}

// Sends the lease and gives it up: through write_owned when the stream can take ownership
// (no copy into the stream's buffer), otherwise through write_all, after which the lease
// is released here. Either way the returned lease is empty on success. The mode applies
// as for write_all.
template <byte_stream S, vtr::frame_allocator_source A>
vtr::task<completion<std::size_t>> send_owned(std::allocator_arg_t, A& a, S& s, vtr::lease l,
                                              cancel_token t = {}, write_mode mode = io::write) {
  if constexpr (owned_write_stream<S>) {
    (void)a;
    co_return co_await s.write_owned(std::move(l), t, mode);
  } else {
    auto c = co_await write_all(std::allocator_arg, a, s, std::move(l), t, mode);
    if (c.status)
      c.buffer.reset();
    co_return c;
  }
}
template <byte_stream S>
vtr::task<completion<std::size_t>> send_owned(S& s, vtr::lease l, cancel_token t = {},
                                              write_mode mode = io::write) {
  return send_owned(std::allocator_arg, vtr::default_frames, s, std::move(l), t, mode);
}

// Sends every unsent range of a gather table (gather.hpp): through write_gather when the
// stream has it, looping over partial writes, otherwise range by range through write_all
// (the mode with the last, io::more with those before it: a stream that holds bytes sends
// the table as one). Status is the bytes sent; the lease comes back with the table advanced
// past them (on an error, past what was sent before it, and nothing more may be written:
// what was given with io::more may never have left). A table with nothing to send is still
// written once, empty, when the mode is not io::write, so a flush or shutdown with no data
// happens (as write_all does; M3 review M3N-4).
template <byte_stream S, vtr::frame_allocator_source A>
vtr::task<completion<std::size_t>> write_all_gather(std::allocator_arg_t, A& a, S& s, vtr::lease l,
                                                    cancel_token t = {},
                                                    write_mode mode = io::write) {
  if (gather::remaining(l) == 0 && mode != io::write) {
    std::byte spare{}; // an empty region to carry the mode
    auto c = co_await write_all(std::allocator_arg, a, s, vtr::lease::borrow({&spare, 1}), t, mode);
    if (!c.status)
      co_return completion<std::size_t>{std::unexpected(c.status.error()), std::move(l)};
    co_return completion<std::size_t>{std::size_t{0}, std::move(l)};
  }
  std::size_t done = 0;
  if constexpr (gather_write_stream<S>) {
    while (gather::remaining(l) > 0) {
      auto c = co_await s.write_gather(std::move(l), t, mode);
      l = std::move(c.buffer);
      if (!c.status)
        co_return completion<std::size_t>{std::unexpected(c.status.error()), std::move(l)};
      if (*c.status == 0)
        co_return completion<std::size_t>{std::unexpected(error::io_failure), std::move(l)};
      done += *c.status;
      gather::advance(l, *c.status);
    }
  } else {
    gather::table tb = gather::read(l);
    std::uint32_t last = tb.count;
    while (last > tb.first && tb.r[last - 1].size == 0)
      --last;
    // Each range is written in place, partial writes advancing the table, so on an error
    // the table stands exactly past the bytes the stream took.
    for (std::uint32_t i = tb.first; i < last; ++i) {
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast): only read from
      auto b = vtr::lease::borrow({const_cast<std::byte*>(tb.r[i].data), tb.r[i].size});
      b.commit(static_cast<std::uint32_t>(tb.r[i].size));
      while (b.size() > 0) {
        auto c = co_await s.write(std::move(b), t, i + 1 == last ? mode : io::more);
        b = std::move(c.buffer);
        if (!c.status)
          co_return completion<std::size_t>{std::unexpected(c.status.error()), std::move(l)};
        if (*c.status == 0)
          co_return completion<std::size_t>{std::unexpected(error::io_failure), std::move(l)};
        done += *c.status;
        gather::advance(l, *c.status);
        b.trim_front(static_cast<std::uint32_t>(*c.status));
      }
    }
  }
  co_return completion<std::size_t>{done, std::move(l)};
}
template <byte_stream S>
vtr::task<completion<std::size_t>> write_all_gather(S& s, vtr::lease l, cancel_token t = {},
                                                    write_mode mode = io::write) {
  return write_all_gather(std::allocator_arg, vtr::default_frames, s, std::move(l), t, mode);
}

} // namespace vtr::io
