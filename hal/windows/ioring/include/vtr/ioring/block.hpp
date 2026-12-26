// A file as an io::block_device over an I/O ring (decisions 0051 and 0212): the Windows
// implementation of the block contract.
//
// Reads and writes are the ring's, at the block's byte offset. flush() is FlushFileBuffers
// on a thread of Windows' pool: it waits for the disk, and the ring's own flush would make
// the port's thread wait. A FUA write is written through on an unbuffered file; Windows
// refuses that on a cached one, where the write is followed by a flush. A short transfer is
// an io_failure (the lease comes back without the partial bytes committed).
//
// Geometry: block_options::block_size and the file's size in whole blocks (a partial last
// block is not addressable). Unbuffered (`direct`), the block size must be a multiple of the
// volume's sector, and buffers are aligned to that sector. Cached, any buffer alignment
// works. The cache is always reported volatile, and FUA is native only when unbuffered.
// queue_depth is the ring's: the transfers that all its files may have under way together.
//
// What holds the calling thread all the same: a cached write copies its bytes in the call, and
// a cached read copies them when the cache has them; an unbuffered write that extends the
// part of a file ever written waits for the disk.
//
// Errors (decision 0096; concepts.hpp's block_device): read_blocks, write_blocks and flush
// throw from their awaiter's await_resume: invalid_argument (invalid_argument) for a request
// the checks refuse or Windows calls invalid, state_conflict (read_only) for a write to a
// file opened read-only, state_conflict (closed) for a file closed before or during the
// operation, invalid_argument (unsupported) for a request the file system does not have,
// out_of_space (no_space) for a full disk, and io_failure for a short transfer and every
// other code. Values: the bytes moved, canceled, and no_buffer_space for full queues or a
// Windows short of memory. The lease is back in its pool when the failure is thrown. open()
// throws (below).
#pragma once

#include <vtr/io/block.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/ioring/ring.hpp>

namespace vtr::ioring {

// How block_file::open opens the file; see the top of this file for the geometry.
struct block_options {
  std::uint32_t block_size = 512;
  bool direct = false;    // FILE_FLAG_NO_BUFFERING: bypass the system cache
  bool read_only = false; // open for reading: writes throw state_conflict (read_only)
  // The geometry's largest transfer; 0 is refused, and it is cut to 2 GiB of blocks.
  std::uint32_t max_transfer_blocks = 2048;
};

// Owns an open file on a ring, and knows the operations under way on it.
class file_handle {
public:
  file_handle() noexcept = default;
  file_handle(ring& on, void* file) noexcept : ring_(&on), file_(file) {}
  file_handle(file_handle&& other) noexcept { take(other); }
  file_handle& operator=(file_handle&& other) noexcept {
    if (this != &other) {
      close();
      take(other);
    }
    return *this;
  }
  ~file_handle() { close(); }
  // Asks for the end of the operations under way, which complete as closed or with the
  // result that came first. Windows' handle is closed when the last of them has ended, at
  // once when there is none: a request that names it may still be queued.
  void close() noexcept;

  [[nodiscard]] void* native() const noexcept { return file_; }
  [[nodiscard]] ring& owner() const noexcept { return *ring_; }
  [[nodiscard]] bool valid() const noexcept { return file_ != nullptr; }

  // For the ring and the operations: `slot` starts on this file; it has ended.
  void track(op_slot& slot) noexcept;
  static void untrack(op_slot& slot) noexcept;

private:
  void take(file_handle& other) noexcept;

  ring* ring_ = nullptr; // kept after a move or close: owner() stays usable
  void* file_ = nullptr;
  op_slot* ops_ = nullptr; // the operations under way, linked through their slots
};

// What one block operation needs until it is submitted.
struct block_params {
  file_handle* file;
  io::block_geometry geometry;
  std::uint64_t lba;
  std::uint32_t count;    // reads
  io::block_write option; // writes
};

// What the slot_awaiter policies of block_file have in common; failures throw through
// io::raise_block_failure (decision 0096).
struct block_ops : io::block_failures {
  using backend_type = ring;
  using table_type = ring::table_type;
  using params_type = block_params;
  static table_type& table(ring& on) noexcept { return on.table(); }
  static void cancel(ring& on, op_slot& slot) noexcept { on.cancel(slot); }
};
// A read's policy.
struct block_read_ops : block_ops {
  using result_type = io::completion<std::size_t>;
  static io::result<bool> submit(ring& on, op_slot& slot, const block_params& request) noexcept;
  static result_type finish(ring& on, op_slot& slot) noexcept;
  static result_type fail(io::error code, vtr::lease&& buffer) noexcept {
    return {std::unexpected(code), std::move(buffer)};
  }
};
// A write's policy.
struct block_write_ops : block_read_ops {
  static io::result<bool> submit(ring& on, op_slot& slot, const block_params& request) noexcept;
  static result_type finish(ring& on, op_slot& slot) noexcept;
};
// A flush's policy.
struct block_flush_ops : block_ops {
  using result_type = io::result<void>;
  static io::result<bool> submit(ring& on, op_slot& slot, const block_params& request) noexcept;
  static result_type finish(ring& on, op_slot& slot) noexcept;
  static result_type fail(io::error code, vtr::lease&&) noexcept { return std::unexpected(code); }
};

// io::block_device over one file on a ring that must outlive it; the contract of each
// operation is io::block_device's (vtr/io/block.hpp), with what is Windows' own at the top
// of this file. An operation's awaiter is awaited before the block_file moves.
class block_file {
public:
  // Nobody can put another medium in (vtr/drive/drive.hpp).
  static constexpr bool medium_stays = true;

  block_file() noexcept = default;
  // Opens the file at `path` (UTF-8).
  // Throws: `invalid_argument` (invalid_argument) for a path that is not UTF-8 or longer
  // than Windows takes, a block size that is not a power of two of at least 512, a transfer
  // limit of 0, a file smaller than one block, or (direct) a block size that is no multiple
  // of the volume's sector; `invalid_argument` (unsupported) for a path that is not a file on
  // a disk or, with `direct`, on a volume that does not tell its sector (a network share);
  // and raise_failure's kind for the code from_win32 gives Windows' (a missing path or a
  // refused permission: io_failure; a write-protected volume, unless read_only:
  // state_conflict (read_only)).
  static block_file open(ring& on, const char* path, const block_options& options = {});

  [[nodiscard]] io::block_geometry geometry() const noexcept { return geometry_; }
  io::slot_awaiter<block_read_ops> read_blocks(std::uint64_t lba, std::uint32_t count,
                                               vtr::lease to, io::cancel_token stop = {}) noexcept {
    return {file_.owner(), std::move(to), params(lba, count, io::block_write::none), stop};
  }
  io::slot_awaiter<block_write_ops>
  write_blocks(std::uint64_t lba, vtr::lease from, io::cancel_token stop = {},
               io::block_write option = io::block_write::none) noexcept {
    return {file_.owner(), std::move(from), params(lba, 0, option), stop};
  }
  io::slot_awaiter<block_flush_ops> flush(io::cancel_token stop = {}) noexcept {
    return {file_.owner(), vtr::lease{}, params(0, 0, io::block_write::none), stop};
  }
  // Ends the operations under way and closes the file; later operations throw
  // state_conflict (closed).
  void close() noexcept { file_.close(); }
  [[nodiscard]] void* native() const noexcept { return file_.native(); }

private:
  block_params params(std::uint64_t lba, std::uint32_t count, io::block_write option) noexcept {
    return {&file_, geometry_, lba, count, option};
  }
  file_handle file_;
  io::block_geometry geometry_{};
};
static_assert(io::block_device<block_file>);

} // namespace vtr::ioring
