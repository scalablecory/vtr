// A hosted program's function-name table, read back from its own file (decision 0107 item
// 10; route (C) of its hosted names): tools/image-builder/trace_names.py --append writes
// the table after the last byte of the executable's ELF, followed by its footer
// (throw_trace::name_table::appended_at), so no address in the program moves. The table's
// offsets are from the ELF's first loaded byte, its header: `__ehdr_start` at run time.
//
// The bytes do not survive a tool that rewrites the file from its sections (`strip`,
// `objcopy`): such a file has no footer, `appended_names` opens no table, and the reader
// falls back to what it had without one (web_host::hosted_symbols: the dynamic symbol
// table). A footer whose size runs past the file, a table cut short, or one whose own
// header is wrong is refused the same way: nothing past the file or the table is read.
//
// Header-only: a program that never constructs one links none of it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <fcntl.h>
#include <optional>
#include <span>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vtr/throw_trace/lines.hpp>
#include <vtr/throw_trace/names.hpp>

namespace vtr::throw_trace::linux_runtime {

// The table appended to one file, mapped read-only for the object's life. Opening reads
// the footer with pread(2) and maps the table's pages with mmap(2); a failure of either,
// or a file with no valid table, leaves `table()` empty. Not copyable or movable: the
// table views the mapping.
class appended_names {
public:
  // The table appended to the file at `path` (a program's own: "/proc/self/exe").
  explicit appended_names(const char* path) noexcept {
    const int fd = ::open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
      return;
    map(fd);
    ::close(fd);
  }
  ~appended_names() {
    if (mapping_ != nullptr)
      ::munmap(mapping_, mapped_bytes_);
  }
  appended_names(const appended_names&) = delete;
  appended_names& operator=(const appended_names&) = delete;

  // The table, or std::nullopt when the file has none (the header comment).
  [[nodiscard]] const std::optional<name_table>& table() const noexcept { return table_; }
  // The table of lines behind it, which trace_names.py writes with --lines.
  [[nodiscard]] const std::optional<line_table>& lines() const noexcept { return lines_; }

private:
  void map(int fd) noexcept {
    struct stat info{};
    std::byte footer[name_table::footer_bytes];
    if (::fstat(fd, &info) != 0 || info.st_size < static_cast<off_t>(sizeof footer))
      return;
    const auto file_size = static_cast<std::uint64_t>(info.st_size);
    if (::pread(fd, footer, sizeof footer, static_cast<off_t>(file_size - sizeof footer)) !=
        static_cast<ssize_t>(sizeof footer))
      return;
    const auto at = name_table::appended_at(footer, file_size);
    if (!at)
      return;
    // mmap's offset is a whole page: map from the page holding the table's first byte.
    const auto page = static_cast<std::uint64_t>(::sysconf(_SC_PAGESIZE));
    const std::uint64_t from = *at / page * page;
    const std::uint64_t bytes = file_size - name_table::footer_bytes - from;
    void* mapping = ::mmap(nullptr, bytes, PROT_READ, MAP_PRIVATE, fd, static_cast<off_t>(from));
    if (mapping == MAP_FAILED)
      return;
    mapping_ = mapping;
    mapped_bytes_ = bytes;
    const std::span<const std::byte> whole(static_cast<const std::byte*>(mapping), bytes);
    const auto table = whole.subspan(static_cast<std::size_t>(*at - from));
    table_ = name_table::open(table);
    if (!table_)
      return;
    const auto rest = table.subspan(table_->size_bytes());
    if (table_->lines_follow())
      lines_ = line_table::open(rest);
    // The footer's size and the tables' own must agree: tables that end before the footer
    // are not those the footer describes.
    if (rest.size() != (lines_ ? lines_->size_bytes() : 0)) {
      table_.reset();
      lines_.reset();
    }
  }

  void* mapping_ = nullptr;         // the mapped pages, or null; unmapped by the destructor
  std::size_t mapped_bytes_ = 0;    // their length
  std::optional<name_table> table_; // a view into the mapping
  std::optional<line_table> lines_; // another, behind it
};

} // namespace vtr::throw_trace::linux_runtime
