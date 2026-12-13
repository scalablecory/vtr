// A file or a block device as an io::block_device over the ring (decision 0051): the
// Linux implementation of the block contract.
//
// Reads and writes are IORING_OP_READ / IORING_OP_WRITE at the block's byte offset; a FUA
// write carries RWF_DSYNC (the kernel sends FUA to a device that has it, else writes and
// flushes); flush() is IORING_OP_FSYNC with IORING_FSYNC_DATASYNC. A short transfer is an
// io_failure (the lease comes back without the partial bytes committed).
//
// Geometry: for a block device node, the logical block size (BLKSSZGET) and size
// (BLKGETSIZE64); for a regular file, block_options::block_size and the file's size in
// whole blocks (a partial last block is not addressable). With O_DIRECT, buffers must be
// aligned to the device's DIO alignment (statx STATX_DIOALIGN, Linux 6.1; else the block
// size), and the block size must be a multiple of the DIO offset alignment. Without it the
// page cache is used and any buffer alignment works. The cache is always reported
// volatile (the page cache, or the device's), and FUA is never native (RWF_DSYNC also
// writes back the file's metadata the data needs). queue_depth is the ring's operation
// table, which the ring's other users share: when it is full, a request fails with
// no_buffer_space at once.
#pragma once

#include <vtr/uring/net.hpp>

namespace vtr::uring {

// How block_file::open opens the file; see the top of this file for the geometry.
struct block_options {
  std::uint32_t block_size = 512; // regular files; a device node uses its own
  bool direct = false;            // O_DIRECT: bypass the page cache
  bool read_only = false;         // open O_RDONLY: writes fail with unsupported
  // The geometry's largest transfer; 0 is refused, and it is cut to 2 GiB of blocks.
  std::uint32_t max_transfer_blocks = 2048;
};

// What one block operation needs, copied into its slot at submission.
struct block_params {
  int fd;
  io::block_geometry g;
  std::uint64_t lba;
  std::uint32_t count;    // reads
  io::block_write option; // writes
};

// The slot_awaiter policies of block_file's read, write and flush.
struct block_read_ops : ops_base {
  using params_type = block_params;
  using result_type = io::completion<std::size_t>;
  static io::result<bool> submit(ring& r, table_type::slot& s, const block_params& p) noexcept;
  static result_type finish(ring& r, table_type::slot& s) noexcept;
  static result_type fail(io::error e, vtr::lease&& l) noexcept {
    return {std::unexpected(e), std::move(l)};
  }
};
struct block_write_ops : block_read_ops {
  static io::result<bool> submit(ring& r, table_type::slot& s, const block_params& p) noexcept;
  static result_type finish(ring& r, table_type::slot& s) noexcept;
};
struct block_flush_ops : ops_base {
  using params_type = block_params;
  using result_type = io::result<void>;
  static io::result<bool> submit(ring& r, table_type::slot& s, const block_params& p) noexcept;
  static result_type finish(ring& r, table_type::slot& s) noexcept;
  static result_type fail(io::error e, vtr::lease&&) noexcept { return std::unexpected(e); }
};

// io::block_device over one descriptor on a ring that must outlive it; the contract of
// each operation is io::block_device's (vtr/io/block.hpp), with the Linux specifics at the
// top of this file.
class block_file {
public:
  block_file() noexcept = default;
  // Opens `path` (a regular file, or a block device node). A regular file smaller than
  // one block, a block size that is not a power of two of at least 512, or (direct) a
  // file system without O_DIRECT fail with invalid_argument or unsupported.
  static io::result<block_file> open(ring& r, const char* path,
                                     const block_options& o = {}) noexcept;

  [[nodiscard]] io::block_geometry geometry() const noexcept { return g_; }
  io::slot_awaiter<block_read_ops> read_blocks(std::uint64_t lba, std::uint32_t count, vtr::lease l,
                                               io::cancel_token t = {}) noexcept {
    return {h_.owner(), std::move(l), params(lba, count, io::block_write::none), t};
  }
  io::slot_awaiter<block_write_ops>
  write_blocks(std::uint64_t lba, vtr::lease l, io::cancel_token t = {},
               io::block_write o = io::block_write::none) noexcept {
    return {h_.owner(), std::move(l), params(lba, 0, o), t};
  }
  io::slot_awaiter<block_flush_ops> flush(io::cancel_token t = {}) noexcept {
    return {h_.owner(), vtr::lease{}, params(0, 0, io::block_write::none), t};
  }
  [[nodiscard]] int fd() const noexcept { return h_.fd(); }
  [[nodiscard]] bool is_device() const noexcept { return device_; }

private:
  block_params params(std::uint64_t lba, std::uint32_t count, io::block_write o) const noexcept {
    return {h_.fd(), g_, lba, count, o};
  }
  fd_handle h_;
  io::block_geometry g_{};
  bool device_ = false;
};
static_assert(io::block_device<block_file>);

} // namespace vtr::uring
