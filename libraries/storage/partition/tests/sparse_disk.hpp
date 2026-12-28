// A disk of any size, of which only the written blocks take memory: for the tests of what reads or
// writes a few places of a large one.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <utility>
#include <vector>
#include <vtr/coro/task_awaiter.hpp>
#include <vtr/io/legacy.hpp>

using block_bytes = std::vector<std::byte>;

// Its blocks are blank until one is written, and its requests end at once.
struct sparse_disk {
  std::uint64_t blocks = 4096;
  std::uint32_t size = 512, most_at_once = 1024;
  std::byte fill{};
  std::map<std::uint64_t, block_bytes> written{};
  std::optional<std::uint64_t> bad{};                           // this block cannot be read
  unsigned bad_times = ~0u;                                     // that often
  std::uint64_t bytes_read = 0;                                 // by all requests
  std::vector<std::pair<std::uint64_t, std::uint64_t>> reads{}; // first, end
  std::vector<std::pair<std::uint64_t, block_bytes>> writes{};  // where, what
  unsigned flushes = 0;
  std::vector<unsigned> flushes_before{};  // each write
  vtr::io::cancel_source* stops = nullptr; // at the read of this number
  std::size_t stops_at = 0;
  std::size_t resized_at = 0; // from the read of this number on it has so many blocks:
  std::uint64_t blocks_then = 0;

  std::span<std::byte> at(std::uint64_t lba) {
    return written.try_emplace(lba, block_bytes(size, fill)).first->second;
  }
  // Bytes that lie in one block, counted from the beginning of the disk.
  std::span<std::byte> bytes(std::uint64_t from, std::size_t count) {
    return at(from / size).subspan(static_cast<std::size_t>(from % size), count);
  }
  vtr::io::block_geometry geometry() const {
    return {.block_size = size, .block_count = blocks, .max_transfer_blocks = most_at_once};
  }
  using transfer = vtr::task_awaiter<vtr::io::completion<std::size_t>>;
  transfer read_blocks(std::uint64_t lba, std::uint32_t count, vtr::lease buffer,
                       vtr::io::cancel_token = {}) {
    return transfer(read(lba, count, std::move(buffer)));
  }
  transfer write_blocks(std::uint64_t lba, vtr::lease data, vtr::io::cancel_token = {},
                        vtr::io::block_write = vtr::io::block_write::none) {
    return transfer(write(lba, std::move(data)));
  }
  vtr::task_awaiter<vtr::io::outcome<void>> flush(vtr::io::cancel_token = {}) {
    ++flushes;
    return vtr::task_awaiter<vtr::io::outcome<void>>(nothing());
  }

private:
  using done = vtr::io::completion<std::size_t>;
  bool fails(std::uint64_t lba, std::uint32_t count) {
    if (lba >= blocks || count > blocks - lba)
      return true;
    if (!bad || *bad < lba || *bad >= lba + count || bad_times == 0)
      return false;
    --bad_times;
    return true;
  }
  vtr::task<done> read(std::uint64_t lba, std::uint32_t count, vtr::lease buffer) {
    reads.emplace_back(lba, lba + count);
    bytes_read += std::uint64_t{count} * size;
    if (stops != nullptr && reads.size() == stops_at)
      stops->request_cancel();
    if (reads.size() == resized_at)
      blocks = blocks_then;
    const std::span<std::byte> to = buffer.spare().first(std::size_t{count} * size);
    if (fails(lba, count))
      co_return done{std::unexpected(vtr::io::error::io_failure), std::move(buffer)};
    std::ranges::fill(to, fill);
    for (auto one = written.lower_bound(lba); one != written.end() && one->first < lba + count;
         ++one)
      std::ranges::copy(one->second, to.data() + (one->first - lba) * size);
    buffer.commit(static_cast<std::uint32_t>(to.size()));
    co_return done{to.size(), std::move(buffer)};
  }
  vtr::task<done> write(std::uint64_t lba, vtr::lease data) {
    const block_bytes all(data.bytes().begin(), data.bytes().end());
    writes.emplace_back(lba, all);
    flushes_before.push_back(flushes);
    written[lba] = all;
    co_return done{all.size(), std::move(data)};
  }
  static vtr::task<vtr::io::outcome<void>> nothing() { co_return vtr::io::outcome<void>{}; }
};
