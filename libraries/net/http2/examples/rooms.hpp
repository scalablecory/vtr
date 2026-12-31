// The handler of http2_rooms.cpp: three pages written into the response's own buffers, its rooms
// (vtr/http/room.hpp). /sketch writes two halves out of order, /lines many lines from one room,
// and /file a file of which three parts are read at once.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/http/room.hpp>
#include <vtr/http/server.hpp>
#include <vtr/uring/block.hpp>

namespace http = vtr::http;
namespace io = vtr::io;

inline void fill(std::span<std::byte> to, std::string_view text) {
  std::memcpy(to.data(), text.data(), text.size());
}

// guide: sketch
// Two halves of one buffer. The order of the writes is the order of the page.
vtr::task<void> sketch(http::room_stream auto& out) {
  auto buf = co_await out.send_room();
  if (!buf)
    co_return; // the response has ended or failed: nothing to say
  fill(buf.slice(6, 6), "first ");
  fill(buf.slice(0, 6), "second");
  out.write(buf.slice(6, 6), io::more);
  out.write(buf.slice(0, 6), io::flush); // the client reads "first second"
  buf.consume(12);
}
// guide: end

// guide: lines
// Many lines from one buffer, and another buffer when it is used up.
vtr::task<void> lines(http::room_stream auto& out, int count) {
  constexpr std::size_t longest = 32;
  http::room buf;
  for (int i = 1; i <= count; ++i) {
    if (buf.size() < longest && !(buf = co_await out.send_room()))
      co_return;
    http::slice line = buf.slice(0, longest);
    const int n =
        std::snprintf(reinterpret_cast<char*>(line.bytes().data()), longest, "line %d\n", i);
    const auto size = static_cast<std::size_t>(n);
    out.write(std::move(line).first(size), io::write); // only what was filled
    buf.consume(size);
  }
}
// guide: end

// guide: file
// A file on the disk, read in blocks. Its last bytes, fewer than a block, are in `tail`.
struct disk_file {
  vtr::uring::block_file blocks;
  std::string tail;
  [[nodiscard]] std::uint64_t in_blocks() const {
    return blocks.geometry().block_count * blocks.geometry().block_size;
  }
};

// Writes three parts of a file in their order, whichever is read first.
template <class Out>
struct in_order {
  Out& out;
  std::array<std::optional<http::slice>, 3> there{};
  std::size_t next = 0;

  void done(std::size_t i, http::slice&& part, std::size_t wanted, std::size_t got) {
    if (got != wanted)
      return out.abort(); // a hole in the file: the client must see that it is cut
    there[i] = std::move(part).first(got);
    for (; next < there.size() && there[next]; ++next)
      out.write(std::move(*there[next]));
  }
};

template <class Out>
vtr::task<void> read_part(in_order<Out>& to, std::size_t i, http::slice into, disk_file& from,
                          std::uint64_t at) {
  const std::uint64_t size = from.in_blocks();
  const std::size_t wanted = std::min<std::uint64_t>(into.size(), size - std::min(at, size));
  std::size_t got = 0;
  if (wanted != 0) {
    const std::uint32_t block = from.blocks.geometry().block_size;
    // The read has the slice's memory until it ends, also when the client leaves meanwhile.
    const auto read = co_await from.blocks.read_blocks(
        at / block, static_cast<std::uint32_t>(wanted / block), into.lease());
    if (read.status)
      got = read.buffer.size();
  }
  to.done(i, std::move(into), wanted, got);
}

template <http::room_stream Out>
vtr::task<void> send_file(Out& out, disk_file& file) {
  out.content_type = "application/octet-stream";
  out.content_length = file.in_blocks() + file.tail.size(); // so a part forgotten is found
  for (std::uint64_t at = 0; at < file.in_blocks();) {
    auto buf = co_await out.send_room();
    if (!buf)
      co_return;
    const std::uint32_t block = file.blocks.geometry().block_size;
    const std::size_t part = buf.size() / 3 / block * block;
    in_order<Out> parts{out};
    co_await vtr::when_all(read_part(parts, 0, buf.slice(0, part), file, at),
                           read_part(parts, 1, buf.slice(part, part), file, at + part),
                           read_part(parts, 2, buf.slice(2 * part, part), file, at + 2 * part));
    at += 3 * part;
  }
  (void)co_await out.write(file.tail);
}
// guide: end

// guide: pages
struct pages {
  disk_file& file;

  // For HTTP/2, whose responses give rooms.
  vtr::task<void> stream(const http::request_head& request, auto&, http::room_stream auto& out) {
    if (request.target == "/sketch") {
      co_await sketch(out);
    } else if (request.target == "/lines") {
      co_await lines(out, 10'000);
    } else if (request.target == "/file") {
      co_await send_file(out, file);
    } else {
      out.status = 404;
      (void)co_await out.write("ask for /sketch, /lines or /file\n");
    }
  }

  // For HTTP/1.1, whose responses don't yet.
  vtr::task<void> stream(const http::request_head&, auto&, http::plain_stream auto& out) {
    out.status = 505; // HTTP Version Not Supported
    (void)co_await out.write("These pages need HTTP/2, and this was HTTP/1.1.\n");
  }
};
// guide: end
