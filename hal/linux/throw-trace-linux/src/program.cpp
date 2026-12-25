// What throw-trace's printer asks of Linux (vtr/throw_trace/printer.hpp): the tables appended
// to the program's own file, the shared library an address lies in, the program's build id,
// and standard error. And the memory for more records than the static ones (attach.hpp).
// Nothing here takes memory from the heap.
#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <dlfcn.h>
#include <elf.h>
#include <link.h>
#include <new>
#include <span>
#include <string_view>
#include <sys/mman.h>
#include <unistd.h>
#include <vtr/throw_trace/appended.hpp>
#include <vtr/throw_trace/attach.hpp>
#include <vtr/throw_trace/printer.hpp>

// The program's first loaded byte, its ELF header, and its end: both linkers define them for
// a program that refers to them.
// NOLINTBEGIN(readability-identifier-naming,bugprone-reserved-identifier): the linker's
extern "C" const ElfW(Ehdr) __ehdr_start;
extern "C" const char _end[];
// NOLINTEND(readability-identifier-naming,bugprone-reserved-identifier)

namespace vtr::throw_trace::detail {
namespace {

// The build id in the program's own notes (the GNU note, elf(5)), empty when it has none.
std::span<const unsigned char> build_id() noexcept {
  const auto start = reinterpret_cast<std::uintptr_t>(&__ehdr_start);
  const auto* const headers =
      reinterpret_cast<const ElfW(Phdr)*>(start + __ehdr_start.e_phoff); // NOLINT
  std::uintptr_t first = 0; // the address of the first loaded byte as it was linked
  for (std::size_t i = 0; i < __ehdr_start.e_phnum; ++i)
    if (headers[i].p_type == PT_LOAD) {
      first = headers[i].p_vaddr - headers[i].p_offset;
      break;
    }
  const auto padded = [](std::size_t size) { return (size + 3) / 4 * 4; };
  for (std::size_t i = 0; i < __ehdr_start.e_phnum; ++i) {
    if (headers[i].p_type != PT_NOTE)
      continue;
    const auto* at = reinterpret_cast<const unsigned char*>(start + headers[i].p_vaddr - first);
    std::size_t left = headers[i].p_memsz;
    while (left >= sizeof(ElfW(Nhdr))) {
      ElfW(Nhdr) note;
      std::memcpy(&note, at, sizeof note);
      const std::size_t name = sizeof note + padded(note.n_namesz);
      const std::size_t whole = name + padded(note.n_descsz);
      if (whole > left)
        break;
      if (note.n_type == NT_GNU_BUILD_ID && note.n_namesz == sizeof "GNU" &&
          std::memcmp(at + sizeof note, "GNU", sizeof "GNU") == 0)
        return {at + name, note.n_descsz};
      at += whole;
      left -= whole;
    }
  }
  return {};
}

} // namespace

program this_program() noexcept {
  // Never destroyed: a program that ends can still fail, after its static objects are gone.
  alignas(
      linux_runtime::appended_names) static std::byte room[sizeof(linux_runtime::appended_names)];
  static const program found = [] noexcept {
    const auto* const own = new (room) linux_runtime::appended_names("/proc/self/exe");
    return program{.names = own->table(),
                   .lines = own->lines(),
                   .start = reinterpret_cast<std::uintptr_t>(&__ehdr_start),
                   .end = reinterpret_cast<std::uintptr_t>(_end)};
  }();
  return found;
}

loaded_file file_at(std::uintptr_t address) noexcept {
  Dl_info info{};
  if (dladdr(reinterpret_cast<const void*>(address), &info) == 0 || info.dli_fname == nullptr)
    return {};
  const std::string_view path = info.dli_fname;
  return {.name = path.substr(path.rfind('/') + 1), // npos + 1 is 0
          .start = reinterpret_cast<std::uintptr_t>(info.dli_fbase)};
}

std::string_view program_line(std::span<char> out) noexcept {
  std::size_t size = 0;
  const auto put = [&](std::string_view text) noexcept {
    for (const char c : text)
      if (size < out.size())
        out[size++] = c;
  };
  constexpr char digits[] = "0123456789abcdef";
  const std::span<const unsigned char> id = build_id();
  put("build ");
  for (const unsigned char byte : id) {
    put({&digits[byte >> 4], 1});
    put({&digits[byte & 15U], 1});
  }
  put(id.empty() ? "- at 0x" : " at 0x");
  const auto start = reinterpret_cast<std::uintptr_t>(&__ehdr_start);
  int shift = 8 * sizeof start - 4;
  while (shift > 0 && start >> shift == 0)
    shift -= 4;
  for (; shift >= 0; shift -= 4)
    put({&digits[start >> shift & 15U], 1});
  return {out.data(), size};
}

void write_line(std::string_view text) noexcept {
  while (!text.empty()) {
    const ssize_t written = ::write(STDERR_FILENO, text.data(), text.size());
    if (written > 0)
      text.remove_prefix(static_cast<std::size_t>(written));
    else if (written == 0 || errno != EINTR)
      return; // nobody reads it
  }
}

void* block_memory() noexcept {
  const int error = errno; // a throw leaves it as it was
  void* const memory =
      ::mmap(nullptr, block_bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  errno = error;
  return memory != MAP_FAILED ? memory : nullptr;
}

} // namespace vtr::throw_trace::detail
