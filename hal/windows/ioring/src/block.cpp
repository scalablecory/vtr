#include "system.hpp"

#include <algorithm>
#include <limits>
#include <string>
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
// The name as Windows takes it. A NUL inside would cut it, and so name another file.
std::wstring windows_name(file_name path) {
  std::wstring name(path.wide());
  if (const std::string_view utf8 = path.utf8(); !utf8.empty()) {
    if (utf8.size() > std::numeric_limits<int>::max())
      vtr::raise<vtr::invalid_argument>(io::error::invalid_argument);
    const int bytes = static_cast<int>(utf8.size());
    name.resize(utf8.size()); // never more units than bytes
    const int units = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), bytes,
                                            name.data(), bytes);
    if (units == 0)
      vtr::raise<vtr::invalid_argument>(io::error::invalid_argument);
    name.resize(static_cast<std::size_t>(units));
  }
  if (name.find(L'\0') != std::wstring::npos)
    vtr::raise<vtr::invalid_argument>(io::error::invalid_argument);
  return name;
}

// Throws what `code` means, which Windows gave for opening or making the file `name`.
[[noreturn]] void raise_refusal(const std::wstring& name, DWORD code, bool to_write) {
  // For a folder and for a file marked read-only Windows says "access denied", as for a
  // missing permission.
  const DWORD marks = ::GetFileAttributesW(name.c_str());
  if (marks != INVALID_FILE_ATTRIBUTES) {
    if ((marks & FILE_ATTRIBUTE_DIRECTORY) != 0)
      vtr::raise<vtr::invalid_argument>(error::directory);
    if (code == ERROR_ACCESS_DENIED && to_write && (marks & FILE_ATTRIBUTE_READONLY) != 0)
      vtr::raise<vtr::state_conflict>(io::error::read_only);
  }
  switch (code) {
  case ERROR_FILE_NOT_FOUND:
  case ERROR_PATH_NOT_FOUND:
  case ERROR_INVALID_DRIVE:
  case ERROR_BAD_NETPATH:
  case ERROR_BAD_NET_NAME:
    vtr::raise<vtr::state_conflict>(error::not_found);
  case ERROR_SHARING_VIOLATION:
  case ERROR_LOCK_VIOLATION:
  case ERROR_USER_MAPPED_FILE:
    vtr::raise<vtr::state_conflict>(error::in_use);
  case ERROR_FILE_EXISTS:
  case ERROR_ALREADY_EXISTS:
    vtr::raise<vtr::state_conflict>(error::exists);
  case ERROR_ACCESS_DENIED:
  case ERROR_PRIVILEGE_NOT_HELD:
  case ERROR_CANT_ACCESS_FILE:
    vtr::raise<vtr::io_failure>(error::not_allowed);
  case ERROR_INVALID_NAME:
  case ERROR_BAD_PATHNAME:
  case ERROR_FILENAME_EXCED_RANGE:
    vtr::raise<vtr::invalid_argument>(io::error::invalid_argument);
  default:
    io::raise_failure(iocp::from_win32(code));
  }
}

void check_options(const block_options& options) {
  if (options.block_size < 512 || (options.block_size & (options.block_size - 1)) != 0 ||
      options.max_transfer_blocks == 0)
    vtr::raise<vtr::invalid_argument>(io::error::invalid_argument);
}
// The bytes of `blocks`, which Windows counts with a sign.
std::int64_t bytes_of(std::uint64_t blocks, std::uint32_t block_size) {
  if (blocks == 0 || blocks > std::uint64_t{std::numeric_limits<std::int64_t>::max()} / block_size)
    vtr::raise<vtr::invalid_argument>(io::error::invalid_argument);
  return static_cast<std::int64_t>(blocks * block_size);
}

HANDLE open_as(const std::wstring& name, const block_options& options, DWORD how) {
  const DWORD access = options.read_only ? GENERIC_READ : GENERIC_READ | GENERIC_WRITE;
  // Shared as a file is on Linux: whoever may open it may also change or remove it.
  const HANDLE file = ::CreateFileW(
      name.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, how,
      FILE_FLAG_OVERLAPPED | (options.direct ? FILE_FLAG_NO_BUFFERING : 0), nullptr);
  if (file == INVALID_HANDLE_VALUE)
    raise_refusal(name, ::GetLastError(), !options.read_only);
  return file;
}
// Makes the file at least `bytes` long. Another program may have made it longer before; what
// one adds between the two calls here is cut, for Windows has no call that only lengthens.
void lengthen(HANDLE file, std::int64_t bytes) {
  LARGE_INTEGER now{};
  if (::GetFileSizeEx(file, &now) == 0)
    io::raise_failure(iocp::from_win32(::GetLastError()));
  if (now.QuadPart >= bytes)
    return;
  FILE_END_OF_FILE_INFO end{};
  end.EndOfFile.QuadPart = bytes;
  if (::SetFileInformationByHandle(file, FileEndOfFileInfo, &end, sizeof end) == 0)
    io::raise_failure(iocp::from_win32(::GetLastError()));
}
// Removes a file that create() made, unless it is kept, or another program has given it a
// size meanwhile. By a handle of its own and not by name: another file may have the name now.
class made_file {
public:
  explicit made_file(HANDLE file, bool made) noexcept
      : file_(made ? ::ReOpenFile(file, DELETE | FILE_READ_ATTRIBUTES,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0)
                   : INVALID_HANDLE_VALUE) {}
  made_file(const made_file&) = delete;
  made_file& operator=(const made_file&) = delete;
  void keep() noexcept { kept_ = true; }
  ~made_file() {
    if (file_ == INVALID_HANDLE_VALUE)
      return;
    LARGE_INTEGER size{};
    if (!kept_ && ::GetFileSizeEx(file_, &size) != 0 && size.QuadPart == 0) {
      FILE_DISPOSITION_INFO gone{.DeleteFile = TRUE}; // when its last handle is closed
      ::SetFileInformationByHandle(file_, FileDispositionInfo, &gone, sizeof gone);
    }
    ::CloseHandle(file_);
  }

private:
  HANDLE file_;
  bool kept_ = false;
};
} // namespace

block_file block_file::open(ring& on, file_name path, const block_options& options) {
  check_options(options);
  block_file f; // closes the file if a check throws
  f.take(on, open_as(windows_name(path), options, OPEN_EXISTING), options, 0);
  return f;
}

block_file block_file::create(ring& on, file_name path, const create_options& options) {
  const block_options as{.block_size = options.block_size,
                         .direct = options.direct,
                         .max_transfer_blocks = options.max_transfer_blocks};
  check_options(as);
  (void)bytes_of(options.blocks, options.block_size); // refused before there is a file
  const std::wstring name = windows_name(path);
  const HANDLE file = open_as(name, as, options.or_open ? OPEN_ALWAYS : CREATE_NEW);
  const bool existed = options.or_open && ::GetLastError() == ERROR_ALREADY_EXISTS;
  made_file made(file, !existed && ::GetFileType(file) == FILE_TYPE_DISK);
  block_file f;
  f.take(on, file, as, options.blocks);
  made.keep();
  return f;
}

void block_file::grow(std::uint64_t blocks) {
  if (!file_.valid())
    vtr::raise<vtr::state_conflict>(io::error::closed);
  if (geometry_.read_only)
    vtr::raise<vtr::state_conflict>(io::error::read_only);
  if (blocks < geometry_.block_count)
    vtr::raise<vtr::invalid_argument>(io::error::invalid_argument);
  lengthen(file_.native(), bytes_of(blocks, geometry_.block_size));
  geometry_.block_count = blocks;
}

void block_file::take(ring& on, void* file, const block_options& options, std::uint64_t blocks) {
  file_ = file_handle(on, file);
  LARGE_INTEGER bytes{};
  if (::GetFileType(file) != FILE_TYPE_DISK)
    vtr::raise<vtr::invalid_argument>(io::error::unsupported);
  if (::GetFileSizeEx(file, &bytes) == 0)
    io::raise_failure(iocp::from_win32(::GetLastError()));
  io::block_geometry& g = geometry_;
  g.block_size = options.block_size;
  g.block_count = std::max(static_cast<std::uint64_t>(bytes.QuadPart) / g.block_size, blocks);
  if (g.block_count == 0)
    vtr::raise<vtr::invalid_argument>(error::too_small);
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
    vtr::raise<vtr::invalid_argument>(io::error::invalid_argument);
  if (blocks != 0)
    lengthen(file, bytes_of(blocks, g.block_size));
}

} // namespace vtr::ioring
