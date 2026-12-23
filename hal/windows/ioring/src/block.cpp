#include "system.hpp"

#include <array>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/ioring/block.hpp>

namespace vtr::ioring {

// --- the file -----------------------------------------------------------------------------

void file_handle::close() noexcept {
  void* file = std::exchange(file_, nullptr);
  if (file == nullptr)
    return;
  op_slot* next = std::exchange(ops_, nullptr);
  if (next == nullptr) {
    ::CloseHandle(file);
    return;
  }
  // Every one is marked before the first is canceled, so none takes itself for the last.
  for (op_slot* s = next; s != nullptr; s = s->payload.file_next)
    s->payload.owner = nullptr;
  for (op_slot* s = next; s != nullptr; s = s->payload.file_next)
    ring_->cancel(*s);
}

void file_handle::take(file_handle& other) noexcept {
  ring_ = other.ring_;
  file_ = std::exchange(other.file_, nullptr);
  ops_ = std::exchange(other.ops_, nullptr);
  for (op_slot* s = ops_; s != nullptr; s = s->payload.file_next)
    s->payload.owner = this;
}

void file_handle::track(op_slot& slot) noexcept {
  slot.payload.file = file_;
  slot.payload.owner = this;
  slot.payload.file_prev = nullptr;
  slot.payload.file_next = ops_;
  if (ops_ != nullptr)
    ops_->payload.file_prev = &slot;
  ops_ = &slot;
}

void file_handle::untrack(op_slot& slot) noexcept {
  const op_payload& p = slot.payload;
  if (p.file_next != nullptr)
    p.file_next->payload.file_prev = p.file_prev;
  if (p.file_prev != nullptr)
    p.file_prev->payload.file_next = p.file_next;
  else if (p.owner != nullptr)
    p.owner->ops_ = p.file_next;
  // The last operation of a file closed meanwhile.
  if (p.owner == nullptr && p.file_next == nullptr && p.file_prev == nullptr)
    ::CloseHandle(p.file);
}

// --- the operations -----------------------------------------------------------------------

namespace {
// Makes the slot the file's, for a transfer of `bytes`.
void track(ring& on, op_slot& slot, const block_params& request, std::uint32_t bytes) noexcept {
  slot.payload = op_payload{};
  slot.payload.on = &on;
  slot.payload.wanted = bytes;
  request.file->track(slot);
}
// The outcome of handing the slot over: "the completion comes later", or full queues.
io::result<bool> started(op_slot& slot, bool ok) noexcept {
  if (ok)
    return false;
  file_handle::untrack(slot);
  return std::unexpected(io::error::no_buffer_space);
}
// The error of an operation that ended with a failure. One that a close ended is closed.
io::error error_of(const op_slot& slot) noexcept {
  const auto code = iocp::from_win32(static_cast<std::uint32_t>(-slot.result));
  return code == io::error::canceled && slot.payload.owner == nullptr ? io::error::closed : code;
}
std::uint64_t offset_of(const block_params& request) noexcept {
  return request.lba * request.geometry.block_size;
}
} // namespace

io::result<bool> block_read_ops::submit(ring& on, op_slot& slot,
                                        const block_params& request) noexcept {
  if (!request.file->valid())
    return std::unexpected(io::error::closed);
  const auto bytes =
      io::check_block_read(request.geometry, request.lba, request.count, slot.buffer);
  if (!bytes)
    return std::unexpected(bytes.error());
  track(on, slot, request, *bytes);
  return started(slot, on.queue_read(slot, slot.buffer.spare().data(), offset_of(request)));
}

block_read_ops::result_type block_read_ops::finish(ring&, op_slot& slot) noexcept {
  if (slot.result < 0)
    return {std::unexpected(error_of(slot)), std::move(slot.buffer)};
  // All or nothing: a short read is a failure, and its bytes are not committed.
  if (slot.result != std::int64_t{slot.payload.wanted})
    return {std::unexpected(io::error::io_failure), std::move(slot.buffer)};
  slot.buffer.commit(slot.payload.wanted);
  return {std::size_t{slot.payload.wanted}, std::move(slot.buffer)};
}

io::result<bool> block_write_ops::submit(ring& on, op_slot& slot,
                                         const block_params& request) noexcept {
  if (!request.file->valid())
    return std::unexpected(io::error::closed);
  const auto count = io::check_block_write(request.geometry, request.lba, slot.buffer);
  if (!count)
    return std::unexpected(count.error());
  track(on, slot, request, slot.buffer.size());
  const bool durable = request.option == io::block_write::fua;
  const bool through = durable && request.geometry.native_fua;
  slot.payload.flush_after = durable && !through;
  return started(slot,
                 on.queue_write(slot, slot.buffer.bytes().data(), offset_of(request), through));
}

block_write_ops::result_type block_write_ops::finish(ring&, op_slot& slot) noexcept {
  if (slot.result < 0)
    return {std::unexpected(error_of(slot)), std::move(slot.buffer)};
  if (slot.result != std::int64_t{slot.payload.wanted})
    return {std::unexpected(io::error::io_failure), std::move(slot.buffer)};
  return {std::size_t{slot.payload.wanted}, std::move(slot.buffer)};
}

io::result<bool> block_flush_ops::submit(ring& on, op_slot& slot,
                                         const block_params& request) noexcept {
  if (!request.file->valid())
    return std::unexpected(io::error::closed);
  if (request.geometry.read_only) { // nothing of this file's to flush, and Windows refuses to
    slot.result = 0;
    return true;
  }
  track(on, slot, request, 0);
  return started(slot, on.start_flush(slot));
}

block_flush_ops::result_type block_flush_ops::finish(ring&, op_slot& slot) noexcept {
  if (slot.result < 0)
    return std::unexpected(error_of(slot));
  return {};
}

// --- opening ------------------------------------------------------------------------------

namespace {
struct wide_path {
  std::array<wchar_t, 1024> text{};
  explicit wide_path(const char* path) {
    if (::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, text.data(),
                              static_cast<int>(text.size())) == 0)
      vtr::raise<vtr::invalid_argument>(io::error::invalid_argument);
  }
};
} // namespace

block_file block_file::open(ring& on, const char* path, const block_options& options) {
  if (options.block_size < 512 || (options.block_size & (options.block_size - 1)) != 0 ||
      options.max_transfer_blocks == 0)
    vtr::raise<vtr::invalid_argument>(io::error::invalid_argument);
  const wide_path name(path);
  const DWORD access = options.read_only ? GENERIC_READ : GENERIC_READ | GENERIC_WRITE;
  // Shared as a file is on Linux: whoever may open it may also change or remove it.
  const HANDLE file = ::CreateFileW(
      name.text.data(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
      OPEN_EXISTING, FILE_FLAG_OVERLAPPED | (options.direct ? FILE_FLAG_NO_BUFFERING : 0), nullptr);
  if (file == INVALID_HANDLE_VALUE)
    io::raise_failure(iocp::from_win32(::GetLastError()));
  block_file f; // closes the file if a check below throws
  f.file_ = file_handle(on, file);
  LARGE_INTEGER bytes{};
  if (::GetFileType(file) != FILE_TYPE_DISK || ::GetFileSizeEx(file, &bytes) == 0)
    vtr::raise<vtr::invalid_argument>(io::error::unsupported);
  io::block_geometry& g = f.geometry_;
  g.block_size = options.block_size;
  g.block_count = static_cast<std::uint64_t>(bytes.QuadPart) / g.block_size;
  g.max_transfer_blocks = options.max_transfer_blocks;
  // Leases are at most 4 GiB; keep a transfer inside that.
  if (std::uint64_t{g.max_transfer_blocks} * g.block_size > 0x80000000u)
    g.max_transfer_blocks = 0x80000000u / g.block_size;
  g.buffer_alignment = 1;
  if (options.direct) {
    FILE_STORAGE_INFO volume{};
    if (::GetFileInformationByHandleEx(file, FileStorageInfo, &volume, sizeof volume) == 0)
      vtr::raise<vtr::invalid_argument>(io::error::unsupported);
    if (volume.LogicalBytesPerSector == 0 || g.block_size % volume.LogicalBytesPerSector != 0)
      vtr::raise<vtr::invalid_argument>(io::error::invalid_argument);
    g.buffer_alignment = volume.LogicalBytesPerSector;
  }
  g.queue_depth = on.entries();
  g.read_only = options.read_only;
  g.volatile_cache = true;
  g.native_fua = options.direct;
  if (!io::valid_geometry(g))
    vtr::raise<vtr::invalid_argument>(io::error::invalid_argument); // smaller than one block
  return f;
}

} // namespace vtr::ioring
