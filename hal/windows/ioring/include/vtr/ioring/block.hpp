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
// Windows short of memory. The lease is back in its pool when the failure is thrown. open(),
// create() and grow() throw what is said at each, with the codes of `ioring::error` for what
// a person can do something about.
#pragma once

#include <concepts>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/io/block.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/ioring/ring.hpp>

namespace vtr::ioring {

// Why a file could not be opened or made.
enum class error : std::uint8_t {
  not_found = 1, // no such file, or no such folder, drive or share on the way to it
  in_use,        // another program has it open and does not share it, or holds a lock on it
  directory,     // the path names a folder
  not_allowed,   // this user may not open it so, or not make a file there
  exists,        // create() without or_open
  too_small,     // smaller than one block
};
constexpr auto errors_of(error) {
  return vtr::list_errors<error>("ioring",
                                 {{error::not_found, "there is no such file"},
                                  {error::in_use, "another program is using the file"},
                                  {error::directory, "this is a folder, not a file"},
                                  {error::not_allowed, "this user has no permission for the file"},
                                  {error::exists, "there is such a file already"},
                                  {error::too_small, "the file is smaller than one block"}});
}
constexpr vtr::errc to_errc(error code) noexcept {
  switch (code) {
  case error::not_found:
    return vtr::errc::not_found;
  case error::exists:
    return vtr::errc::exists;
  case error::directory:
    return vtr::errc::unsupported;
  case error::too_small:
    return vtr::errc::invalid_argument;
  case error::in_use:
  case error::not_allowed:
    break;
  }
  return vtr::errc::io_failure;
}

// A file's name as an argument: a std::filesystem::path, UTF-8 text or wide text. It is only
// looked at during the call.
class file_name {
public:
  template <class Text>
    requires std::convertible_to<const Text&, std::string_view>
  file_name(const Text& utf8) : utf8_(utf8) {}
  template <class Text>
    requires std::convertible_to<const Text&, std::wstring_view>
  file_name(const Text& wide) : wide_(wide) {}
  template <class Path>
    requires requires(const Path& path) {
      { path.native() } -> std::convertible_to<std::wstring_view>;
    }
  file_name(const Path& path) : wide_(path.native()) {}

  // One of the two is empty.
  [[nodiscard]] std::string_view utf8() const noexcept { return utf8_; }
  [[nodiscard]] std::wstring_view wide() const noexcept { return wide_; }

private:
  std::string_view utf8_;
  std::wstring_view wide_;
};

// How block_file::open opens the file; see the top of this file for the geometry.
struct block_options {
  std::uint32_t block_size = 512;
  bool direct = false;    // FILE_FLAG_NO_BUFFERING: bypass the system cache
  bool read_only = false; // open for reading: writes throw state_conflict (read_only)
  // The geometry's largest transfer; 0 is refused, and it is cut to 2 GiB of blocks.
  std::uint32_t max_transfer_blocks = 2048;
};

// How block_file::create makes the file. The others are block_options'.
struct create_options {
  std::uint64_t blocks = 0; // its size, which must be given
  std::uint32_t block_size = 512;
  bool direct = false;
  std::uint32_t max_transfer_blocks = 2048;
  // Opens a file that exists, with what is in it. It grows to `blocks` when it is smaller.
  bool or_open = false;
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
  // Opens the file at `path`, and shares it with whoever else may open it.
  // Throws: `state_conflict` with error::not_found or error::in_use, or (read_only) for a
  // file marked read-only or on a write-protected volume, unless options.read_only;
  // `io_failure` with error::not_allowed; `invalid_argument` with error::directory or
  // error::too_small, (invalid_argument) for a name that Windows cannot have or that is not
  // UTF-8, a block size that is not a power of two of at least 512, a transfer limit of 0 or
  // (direct) a block size that is no multiple of the volume's sector, and (unsupported) for
  // what is not a file on a disk or, with `direct`, lies on a volume that does not tell its
  // sector (a network share); std::bad_alloc; and for any other code of Windows'
  // raise_failure's kind of what from_win32 makes of it.
  static block_file open(ring& on, file_name path, const block_options& options = {});
  // Makes a file of options.blocks blocks at `path`, whose bytes read as 0, and opens it.
  // A file that it made and cannot open with these options, or that finds no room, is
  // removed again. With options.or_open a file that is there keeps its bytes and is made
  // longer as by grow().
  // Throws: `state_conflict` with error::exists for a file that is there, unless
  // options.or_open; `out_of_space` (no_space) for a disk without that much room;
  // `invalid_argument` (invalid_argument) for a size of 0 blocks or beyond 2^63 bytes; and
  // as open(). error::not_found is a folder that does not exist.
  static block_file create(ring& on, file_name path, const create_options& options);

  // Makes the file `blocks` long, for the operations after this call. What it adds reads as 0;
  // a last block that the file filled only in part keeps those bytes. A file that is longer
  // already stays so. Only one program at a time makes a file longer: what another adds
  // during this call can be cut off again.
  // Throws: `invalid_argument` (invalid_argument) for fewer blocks than there are or beyond
  // 2^63 bytes, `out_of_space` (no_space), `state_conflict` (read_only; closed), and
  // `io_failure`. The file is as before then.
  void grow(std::uint64_t blocks);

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
  // Takes the opened `file`, which has at least `blocks` blocks afterwards.
  void take(ring& on, void* file, const block_options& options, std::uint64_t blocks);
  block_params params(std::uint64_t lba, std::uint32_t count, io::block_write option) noexcept {
    return {&file_, geometry_, lba, count, option};
  }
  file_handle file_;
  io::block_geometry geometry_{};
};
static_assert(io::block_device<block_file>);

} // namespace vtr::ioring
