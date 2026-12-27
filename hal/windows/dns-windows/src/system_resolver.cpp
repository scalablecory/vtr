// system_resolver over the IP Helper API and the hosts file; contract in
// vtr/dns/system_resolver.hpp.
#include <vtr/dns/system_resolver.hpp>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <array>
#include <utility>
#include <vtr/io/address.hpp>

namespace vtr::dns {

namespace {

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

system_file::identity system_file::look_at(const std::wstring& path) noexcept {
  ::WIN32_FILE_ATTRIBUTE_DATA is{};
  if (!::GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &is))
    return {};
  return {.size = joined(is.nFileSizeHigh, is.nFileSizeLow),
          .created = joined(is.ftCreationTime.dwHighDateTime, is.ftCreationTime.dwLowDateTime),
          .written = joined(is.ftLastWriteTime.dwHighDateTime, is.ftLastWriteTime.dwLowDateTime)};
}

// Opened so that an editor may still replace the file.
system_file::system_file(const std::wstring& path) : was(look_at(path)) {
  const ::HANDLE opened = ::CreateFileW(path.c_str(), GENERIC_READ,
                                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (opened != INVALID_HANDLE_VALUE) {
    handle_ = opened;
    return;
  }
  const ::DWORD why = ::GetLastError();
  if (why != ERROR_FILE_NOT_FOUND && why != ERROR_PATH_NOT_FOUND)
    raise<io_failure>(files_error::hosts_unreadable);
  was = {};
}

system_file::~system_file() {
  if (handle_)
    ::CloseHandle(handle_);
}

std::size_t system_file::read(std::span<char> into) {
  ::DWORD got = 0;
  if (handle_ &&
      !::ReadFile(handle_, into.data(), static_cast<::DWORD>(into.size()), &got, nullptr))
    raise<io_failure>(files_error::hosts_unreadable);
  return got;
}

system_resolver::system_resolver(iocp::port& port, exec::executor& loop, const random::key& secret,
                                 const system_files& files)
    : system_resolver_base(loop,
                           {io::legacy_socket_source(iocp::udp6_socket_source{&port}),
                            io::legacy_socket_source(iocp::udp_socket_source{&port})},
                           {io::legacy_stream_source(iocp::tcp6_stream_source{&port}),
                            io::legacy_stream_source(iocp::tcp_stream_source{&port})},
                           secret),
      names_(files.names), hosts_path_(path_of_hosts(files.hosts)), looked_(loop.now()),
      asked_(loop.now()), network_watch_(changed_) {
  try {
    names_watch_.emplace(changed_);
  } catch (const failure&) { // the question every ten seconds does without it: watching()
  }
  reload();
}

void system_resolver::reload() {
  changed_.up.store(false);
  const iphelper::name_settings names = names_();
  this->take_hosts(system_file(hosts_path_));
  this->files_stats_.read += 2;
  looked_ = asked_ = now();
  take(names);
}

void system_resolver::look_again() {
  if (now() - looked_ < look_again_after)
    return;
  looked_ = now();
  if (changed_.up.exchange(false) || now() - asked_ >= ask_again_after)
    ask_again();
  if (!this->hosts_.has_newer() && system_file::look_at(hosts_path_) != this->hosts_.was())
    open_hosts_again();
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
// answers stay then too. searching_resolver reads it, and counts how that ends.
void system_resolver::open_hosts_again() {
  try {
    system_file from(hosts_path_);
    if (from.was != system_file::identity{}) {
      this->begin_hosts(std::move(from));
      return;
    }
  } catch (const failure&) { // counted below: a lookup does not fail for it
  }
  ++this->files_stats_.failed;
}

void system_resolver::take(const iphelper::name_settings& now) noexcept {
  set_servers(now.servers);
  set_search(now.suffixes);
}

vtr::task<system_result> system_resolver::look_up(host_text host, std::uint16_t type,
                                                  io::cancel_token stop) {
  return search_for(*this, host, type, stop);
}

} // namespace vtr::dns
