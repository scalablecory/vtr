// What throw_trace::print asks of Windows (printer.hpp): the functions, files and lines of the
// program's .pdb file through DbgHelp, and the standard error stream.
//
// DbgHelp serves one thread at a time. This file's calls hold a lock of their own and use a
// session of their own, so nothing the program sets up in DbgHelp changes them; a program that
// calls DbgHelp itself while another thread prints has to keep the two apart.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <dbghelp.h>
#include <span>
#include <string_view>
#include <typeinfo>
#include <vtr/throw_trace/printer.hpp>

namespace vtr::throw_trace::detail {
namespace {

constinit SRWLOCK symbols_lock = SRWLOCK_INIT;

// The options are the process's, so they are set for the time of a lookup only.
struct symbols_guard {
  symbols_guard() noexcept {
    AcquireSRWLockExclusive(&symbols_lock);
    before = SymSetOptions(SYMOPT_UNDNAME | SYMOPT_LOAD_LINES | SYMOPT_FAIL_CRITICAL_ERRORS |
                           SYMOPT_NO_PROMPTS);
  }
  symbols_guard(const symbols_guard&) = delete;
  symbols_guard& operator=(const symbols_guard&) = delete;
  ~symbols_guard() {
    SymSetOptions(before);
    ReleaseSRWLockExclusive(&symbols_lock);
  }
  DWORD before;
};

// DbgHelp's name for the session: any value but another session's, so an address of ours.
HANDLE session() noexcept { return &symbols_lock; }

std::string_view utf8(std::wstring_view text, std::span<char> out) noexcept {
  const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                       out.data(), static_cast<int>(out.size()), nullptr, nullptr);
  return {out.data(), static_cast<std::size_t>(std::max(size, 0))};
}

std::wstring_view last_part(std::wstring_view path) noexcept {
  return path.substr(path.find_last_of(L"/\\") + 1);
}

// The module that holds an address: its handle, and its path cut to what fits.
struct module_at {
  HMODULE handle = nullptr;
  wchar_t path[1024];
  explicit module_at(std::uintptr_t address) noexcept {
    path[0] = L'\0';
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<const wchar_t*>(address), &handle) == FALSE)
      handle = nullptr;
    else
      GetModuleFileNameW(handle, path, static_cast<DWORD>(std::size(path)));
  }
};

// Loads the names of `in`, once for each module. Under the lock.
void load(const module_at& in) noexcept {
  static constinit bool open = false;
  if (!open)
    open = SymInitializeW(session(), nullptr, FALSE) != FALSE;
  const auto base = reinterpret_cast<DWORD64>(in.handle);
  if (open && in.handle != nullptr && SymGetModuleBase64(session(), base) == 0)
    SymLoadModuleExW(session(), nullptr, in.path, nullptr, base, 0, nullptr, 0);
}

// A function's name as DbgHelp has it: qualified, without its parameters, with its template
// arguments, which can be longer than the rest of the line. Those become "...".
// Written to `out`, cut to its room; "operator<" and "(anonymous)::<lambda_1>" open no list.
std::wstring_view shortened(std::wstring_view name, std::span<wchar_t> out) noexcept {
  constexpr std::wstring_view list = L"<...>";
  std::size_t size = 0;
  int depth = 0;
  for (std::size_t i = 0; i < name.size() && out.size() - size > list.size(); ++i) {
    const std::wstring_view before = name.substr(0, i);
    const bool in_name = before.empty() || before.ends_with(L"::") ||
                         before.ends_with(L"operator") || before.ends_with(L"operator<");
    if (depth > 0) {
      depth += name[i] == L'<' ? 1 : name[i] == L'>' && name[i - 1] != L'-' ? -1 : 0;
    } else if (name[i] == L'<' && !in_name) {
      depth = 1;
      std::ranges::copy(list, out.subspan(size).begin());
      size += list.size();
    } else {
      out[size++] = name[i];
    }
  }
  return {out.data(), size};
}

// Room for a function's name.
struct symbol {
  static constexpr ULONG max_name = 512;
  alignas(SYMBOL_INFOW) char bytes[sizeof(SYMBOL_INFOW) + max_name * sizeof(wchar_t)] = {};
  SYMBOL_INFOW* info() noexcept {
    auto* const at = reinterpret_cast<SYMBOL_INFOW*>(bytes);
    at->SizeOfStruct = sizeof(SYMBOL_INFOW);
    at->MaxNameLen = max_name;
    return at;
  }
};

} // namespace

void places_at(std::uintptr_t address, bool returns, place_sink each) noexcept {
  // The call that returns to `address` ends before it.
  const std::uintptr_t at = returns ? address - 1 : address;
  const module_at in(at);
  char function[768], file[768], module[768]; // 256 characters of the Basic Multilingual Plane
  place found;
  // Each text is copied out under the lock and handed on without it: `each` runs code of the
  // program's, which may print as well.
  bool more = true;
  for (DWORD i = 0; more; ++i) {
    found = {};
    {
      const symbols_guard guard;
      load(in);
      // At a function's start, what was inlined there is no part of what it is.
      const DWORD inlined = returns ? SymAddrIncludeInlineTrace(session(), at) : 0;
      DWORD context = 0, frame = 0;
      const bool known =
          inlined != 0 && SymQueryInlineTrace(session(), at, 0, at, at, &context, &frame) != FALSE;
      more = known && i < inlined;
      symbol name;
      SYMBOL_INFOW* const info = name.info();
      const BOOL named = more ? SymFromInlineContextW(session(), at, context + i, nullptr, info)
                              : SymFromAddrW(session(), at, nullptr, info);
      wchar_t shorter[256];
      if (named != FALSE)
        found.function = utf8(shortened(info->Name, shorter), function);
      IMAGEHLP_LINEW64 line{};
      line.SizeOfStruct = sizeof line;
      DWORD past = 0;
      const BOOL placed =
          known ? SymGetLineFromInlineContextW(session(), at, context + i, 0, &past, &line)
                : SymGetLineFromAddrW64(session(), at, &past, &line);
      if (named != FALSE && placed != FALSE && line.LineNumber != 0) {
        found.file = utf8(last_part(line.FileName), file);
        found.line = static_cast<std::uint32_t>(line.LineNumber);
      }
    }
    if (more && found.function.empty())
      continue;
    if (found.function.empty() && in.handle != nullptr) {
      found.module = utf8(last_part(in.path), module);
      found.offset = address - reinterpret_cast<std::uintptr_t>(in.handle);
    }
    each.place(each.to, found);
  }
}

std::string_view name_of(const std::type_info& type, std::span<char> out) noexcept {
  const std::string_view raw = type.raw_name();
  if (raw == ".PEAD") // of a thrown `const char*` too: the throw keeps the const elsewhere
    return "char*";
  if (raw == ".?AV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@")
    return "std::string";
  const char* const undecorated = type.name(); // null when it finds no memory
  std::string_view name = undecorated != nullptr ? undecorated : raw;
  for (const std::string_view kind : {"class ", "struct ", "enum ", "union "})
    if (name.starts_with(kind))
      name.remove_prefix(kind.size());
  name = name.substr(0, out.size());
  std::copy(name.begin(), name.end(), out.begin());
  return {out.data(), name.size()};
}

// A frame without a name says its module and its place there, which is all a reader needs.
std::string_view program_line(std::span<char>) noexcept { return {}; }

void write_line(std::string_view text) noexcept {
  const HANDLE to = GetStdHandle(STD_ERROR_HANDLE);
  if (to == nullptr || to == INVALID_HANDLE_VALUE)
    return; // a program without a console, and nothing given in its place
  DWORD mode = 0, written = 0;
  wchar_t wide[1200];
  // A console shows bytes in its own code page, so it is given the characters.
  if (GetConsoleMode(to, &mode) != FALSE) {
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                         wide, static_cast<int>(std::size(wide)));
    WriteConsoleW(to, wide, static_cast<DWORD>(std::max(size, 0)), &written, nullptr);
    return;
  }
  WriteFile(to, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
}

} // namespace vtr::throw_trace::detail
