#include <vtr/uring/block.hpp>

#include <cerrno>
#include <fcntl.h>
#include <linux/fs.h>
#include <linux/stat.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace vtr::uring {

namespace {
// statx without depending on the C library's wrapper and its struct (glibc's has no DIO
// fields before 2.37).
int statx_of(int fd, unsigned mask, struct ::statx& out) noexcept {
  return static_cast<int>(::syscall(SYS_statx, fd, "", AT_EMPTY_PATH, mask, &out));
}

io::result<::io_uring_sqe*> prep_rw(ring& r, ring::table_type::slot& s, unsigned op,
                                    const block_params& p, std::byte* data,
                                    std::uint32_t bytes) noexcept {
  auto e = ops_base::prep(r, s, op, p.fd);
  if (!e)
    return e;
  (*e)->addr = reinterpret_cast<std::uint64_t>(data);
  (*e)->len = bytes;
  (*e)->off = p.lba * p.g.block_size;
  s.payload.iov.iov_len = bytes; // what a complete transfer moves (finish checks it)
  return e;
}
} // namespace

io::result<bool> block_read_ops::submit(ring& r, table_type::slot& s,
                                        const block_params& p) noexcept {
  auto bytes = io::check_block_read(p.g, p.lba, p.count, s.buffer);
  if (!bytes)
    return std::unexpected(bytes.error());
  auto e = prep_rw(r, s, IORING_OP_READ, p, s.buffer.spare().data(), *bytes);
  if (!e)
    return std::unexpected(e.error());
  return false;
}

block_read_ops::result_type block_read_ops::finish(ring&, table_type::slot& s) noexcept {
  if (s.result < 0)
    return {std::unexpected(from_errno(static_cast<int>(-s.result))), std::move(s.buffer)};
  // All or nothing: a short read is a failure, and its bytes are not committed.
  if (static_cast<std::uint64_t>(s.result) != s.payload.iov.iov_len)
    return {std::unexpected(io::error::io_failure), std::move(s.buffer)};
  s.buffer.commit(static_cast<std::uint32_t>(s.result));
  return {static_cast<std::size_t>(s.result), std::move(s.buffer)};
}

io::result<bool> block_write_ops::submit(ring& r, table_type::slot& s,
                                         const block_params& p) noexcept {
  auto count = io::check_block_write(p.g, p.lba, s.buffer);
  if (!count)
    return std::unexpected(count.error());
  auto e = prep_rw(r, s, IORING_OP_WRITE, p, s.buffer.bytes().data(), s.buffer.size());
  if (!e)
    return std::unexpected(e.error());
  if (p.option == io::block_write::fua)
    (*e)->rw_flags = RWF_DSYNC;
  return false;
}

block_write_ops::result_type block_write_ops::finish(ring&, table_type::slot& s) noexcept {
  if (s.result < 0)
    return {std::unexpected(from_errno(static_cast<int>(-s.result))), std::move(s.buffer)};
  if (static_cast<std::uint64_t>(s.result) != s.payload.iov.iov_len)
    return {std::unexpected(io::error::io_failure), std::move(s.buffer)};
  return {static_cast<std::size_t>(s.result), std::move(s.buffer)};
}

io::result<bool> block_flush_ops::submit(ring& r, table_type::slot& s,
                                         const block_params& p) noexcept {
  auto e = prep(r, s, IORING_OP_FSYNC, p.fd);
  if (!e)
    return std::unexpected(e.error());
  (*e)->fsync_flags = IORING_FSYNC_DATASYNC;
  return false;
}

block_flush_ops::result_type block_flush_ops::finish(ring&, table_type::slot& s) noexcept {
  if (s.result < 0)
    return std::unexpected(from_errno(static_cast<int>(-s.result)));
  return {};
}

io::result<block_file> block_file::open(ring& r, const char* path,
                                        const block_options& o) noexcept {
  if (o.block_size < 512 || (o.block_size & (o.block_size - 1)) || o.max_transfer_blocks == 0)
    return std::unexpected(io::error::invalid_argument);
  int flags = (o.read_only ? O_RDONLY : O_RDWR) | O_CLOEXEC;
  if (o.direct)
    flags |= O_DIRECT;
  const int fd = ::open(path, flags);
  if (fd < 0)
    return std::unexpected(errno == EINVAL && o.direct ? io::error::unsupported
                                                       : from_errno(errno));
  block_file f;
  f.h_ = fd_handle(r, fd);
  struct ::stat st{};
  if (::fstat(fd, &st) < 0)
    return std::unexpected(from_errno(errno));
  io::block_geometry& g = f.g_;
  std::uint64_t bytes = 0;
  if (S_ISBLK(st.st_mode)) {
    int ssz = 0;
    std::uint64_t size = 0;
    if (::ioctl(fd, BLKSSZGET, &ssz) < 0 || ::ioctl(fd, BLKGETSIZE64, &size) < 0)
      return std::unexpected(from_errno(errno));
    g.block_size = static_cast<std::uint32_t>(ssz);
    bytes = size;
    f.device_ = true;
  } else if (S_ISREG(st.st_mode)) {
    g.block_size = o.block_size;
    bytes = static_cast<std::uint64_t>(st.st_size);
  } else {
    return std::unexpected(io::error::unsupported);
  }
  g.block_count = bytes / g.block_size;
  g.max_transfer_blocks = o.max_transfer_blocks;
  // Leases are at most 4 GiB; keep a transfer inside that.
  if (std::uint64_t{g.max_transfer_blocks} * g.block_size > 0x80000000u)
    g.max_transfer_blocks = 0x80000000u / g.block_size;
  g.buffer_alignment = 1;
  if (o.direct) {
    struct ::statx sx{};
    std::uint32_t mem_align = g.block_size, off_align = g.block_size;
    if (statx_of(fd, STATX_DIOALIGN, sx) == 0 && (sx.stx_mask & STATX_DIOALIGN)) {
      if (sx.stx_dio_mem_align == 0) // the file system does not do direct I/O here
        return std::unexpected(io::error::unsupported);
      mem_align = sx.stx_dio_mem_align;
      off_align = sx.stx_dio_offset_align;
    }
    if (off_align == 0 || g.block_size % off_align)
      return std::unexpected(io::error::invalid_argument);
    g.buffer_alignment = mem_align;
  }
  g.queue_depth = static_cast<std::uint32_t>(r.table().capacity());
  g.read_only = o.read_only;
  g.volatile_cache = true;
  g.native_fua = false;
  if (!io::valid_geometry(g))
    return std::unexpected(io::error::invalid_argument); // smaller than one block
  return f;
}

} // namespace vtr::uring
