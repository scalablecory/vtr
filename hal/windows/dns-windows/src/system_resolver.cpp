// system_resolver over the IP Helper API and the hosts file; contract in
// vtr/dns/system_resolver.hpp.
#include <vtr/dns/system_resolver.hpp>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <array>
#include <span>
#include <utility>
#include <vtr/dns/search_list.hpp>
#include <vtr/io/address.hpp>

namespace vtr::dns {

namespace {

// Closes its handle. Opened so that an editor may still replace the file.
class open_file {
public:
  explicit open_file(const std::wstring& path) noexcept
      : handle_(::CreateFileW(path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)) {}
  open_file(const open_file&) = delete;
  open_file& operator=(const open_file&) = delete;
  ~open_file() {
    if (is_open())
      ::CloseHandle(handle_);
  }
  [[nodiscard]] bool is_open() const noexcept { return handle_ != INVALID_HANDLE_VALUE; }
  [[nodiscard]] ::HANDLE handle() const noexcept { return handle_; }

private:
  const ::HANDLE handle_;
};

std::uint64_t joined(::DWORD high, ::DWORD low) noexcept { return std::uint64_t{high} << 32 | low; }

// `given` as Windows wants it, or where Windows itself has its hosts file.
std::wstring path_of_hosts(std::string_view given) {
  if (given.empty()) {
    std::array<wchar_t, MAX_PATH + 1> system{};
    if (const ::UINT size = ::GetSystemDirectoryW(system.data(), system.size());
        size == 0 || size > MAX_PATH)
      raise<io_failure>(files_error::hosts_unreadable);
    return std::wstring(system.data()) + L"\\drivers\\etc\\hosts";
  }
  std::wstring path(given.size(), L'\0'); // never more units than bytes
  const int size = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, given.data(),
                                         static_cast<int>(given.size()), path.data(),
                                         static_cast<int>(path.size()));
  path.resize(static_cast<std::size_t>(size));
  return path;
}

} // namespace

system_resolver::system_resolver(iocp::port& port, exec::executor& loop, const random::key& secret,
                                 const system_files& files)
    : system_resolver_base(loop,
                           {io::legacy_socket_source(iocp::udp6_socket_source{&port}),
                            io::legacy_socket_source(iocp::udp_socket_source{&port})},
                           {io::legacy_stream_source(iocp::tcp6_stream_source{&port}),
                            io::legacy_stream_source(iocp::tcp_stream_source{&port})},
                           secret),
      names_(files.names), hosts_path_(path_of_hosts(files.hosts)), looked_(loop.now()),
      asked_(loop.now()),
      watch_([](void* changed) noexcept { static_cast<std::atomic<bool>*>(changed)->store(true); },
             &changed_) {
  reload();
}

system_resolver::identity system_resolver::look_at_hosts() const noexcept {
  ::WIN32_FILE_ATTRIBUTE_DATA is{};
  if (!::GetFileAttributesExW(hosts_path_.c_str(), GetFileExInfoStandard, &is))
    return {};
  return {.size = joined(is.nFileSizeHigh, is.nFileSizeLow),
          .created = joined(is.ftCreationTime.dwHighDateTime, is.ftCreationTime.dwLowDateTime),
          .written = joined(is.ftLastWriteTime.dwHighDateTime, is.ftLastWriteTime.dwLowDateTime)};
}

system_resolver::file system_resolver::read_hosts() const {
  // Before the text is read, so that a change in between is seen the next time.
  file out{.was = look_at_hosts()};
  const open_file from(hosts_path_);
  if (!from.is_open()) {
    const ::DWORD why = ::GetLastError();
    if (why == ERROR_FILE_NOT_FOUND || why == ERROR_PATH_NOT_FOUND)
      return {};
    raise<io_failure>(files_error::hosts_unreadable);
  }
  constexpr std::size_t part = 16 * 1024;
  while (true) {
    const std::size_t before = out.text.size();
    out.text.resize(before + part);
    ::DWORD got = 0;
    if (!::ReadFile(from.handle(), out.text.data() + before, part, &got, nullptr))
      raise<io_failure>(files_error::hosts_unreadable);
    out.text.resize(before + got);
    if (got == 0)
      return out;
    if (out.text.size() > max_file)
      raise<out_of_space>(files_error::too_large);
  }
}

void system_resolver::reload() {
  changed_.store(false);
  const iphelper::name_settings names = names_();
  hosts_ = read_hosts();
  this->files_stats_.read += 2;
  looked_ = asked_ = now();
  take(names);
}

void system_resolver::look_again() {
  if (now() - looked_ < look_again_after)
    return;
  looked_ = now();
  if (changed_.exchange(false) || now() - asked_ >= ask_again_after)
    ask_again();
  if (look_at_hosts() != hosts_.was)
    read_hosts_again();
}

void system_resolver::ask_again() {
  asked_ = now();
  try {
    take(names_());
    ++this->files_stats_.read;
  } catch (const failure&) { // counted: a lookup does not fail for it, and asks the old servers
    ++this->files_stats_.failed;
  }
}

// A file that is gone may be on its way back, from an editor that writes a new one: the old
// answers stay then too.
void system_resolver::read_hosts_again() {
  try {
    file fresh = read_hosts();
    if (fresh.was != identity{}) {
      hosts_ = std::move(fresh);
      ++this->files_stats_.read;
      return;
    }
  } catch (const failure&) { // counted below: a lookup does not fail for it
  }
  ++this->files_stats_.failed;
}

void system_resolver::take(const iphelper::name_settings& now) noexcept {
  set_servers(now.servers);
  std::array<std::string_view, search_list::most> suffixes;
  const std::size_t count = std::min(now.suffixes.size(), suffixes.size());
  std::ranges::copy_n(now.suffixes.begin(), static_cast<std::ptrdiff_t>(count), suffixes.begin());
  set_search(std::span<const std::string_view>(suffixes).first(count));
}

vtr::task<system_result> system_resolver::look_up(host_text host, std::uint16_t type,
                                                  io::cancel_token stop) {
  return search_for(*this, host, type, stop);
}

} // namespace vtr::dns
