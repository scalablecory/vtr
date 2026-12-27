// The questions to Windows; select.hpp picks from the answers.
#include "select.hpp"

#include <charconv>
#include <memory>
#include <vtr/core/failure.hpp>
#include <vtr/iphelper/detail/system.hpp>

namespace vtr::iphelper {

namespace {
[[noreturn]] void refused(::DWORD code) {
  if (code == ERROR_NOT_ENOUGH_MEMORY || code == ERROR_NO_SYSTEM_RESOURCES)
    raise<out_of_space>(errc::no_buffer_space);
  raise<io_failure>(errc::io_failure);
}

// The adapters' list, whose nodes point into one another.
class adapters {
public:
  explicit adapters(::ULONG leave_out) {
    ::ULONG size = 16 * 1024; // Microsoft's advice: one call is then enough on most machines
    // The list may grow between two calls, but not for ever.
    for (int attempt = 0; attempt < 8; ++attempt) {
      list_ = std::make_unique_for_overwrite<std::byte[]>(size);
      const ::ULONG code = ::GetAdaptersAddresses(
          AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | leave_out, nullptr,
          reinterpret_cast<::IP_ADAPTER_ADDRESSES*>(list_.get()), &size);
      if (code == ERROR_SUCCESS)
        return;
      if (code == ERROR_NO_DATA) {
        list_.reset();
        return;
      }
      if (code != ERROR_BUFFER_OVERFLOW)
        refused(code);
    }
    refused(ERROR_BUFFER_OVERFLOW);
  }
  [[nodiscard]] const ::IP_ADAPTER_ADDRESSES* first() const noexcept {
    return reinterpret_cast<const ::IP_ADAPTER_ADDRESSES*>(list_.get());
  }

private:
  std::unique_ptr<std::byte[]> list_; // null: there is none
};

// The suffixes for short names that a policy set, else those that a user set, for the whole
// machine; empty when neither did. The IP Helper API does not tell them apart from the
// machine's domain.
std::wstring suffix_list() {
  for (const wchar_t* key : {L"SOFTWARE\\Policies\\Microsoft\\Windows NT\\DNSClient",
                             L"SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters"}) {
    std::array<wchar_t, 2048> text{}; // Microsoft's limit is 1023 characters
    ::DWORD size = sizeof text;       // in bytes
    if (::RegGetValueW(HKEY_LOCAL_MACHINE, key, L"SearchList", RRF_RT_REG_SZ, nullptr, text.data(),
                       &size) == ERROR_SUCCESS &&
        text[0] != L'\0')
      return text.data();
  }
  return {};
}

// The metric of interface `index`, or nothing when `family` is not connected there.
std::optional<::ULONG> connected_metric(::ADDRESS_FAMILY family, std::uint32_t index) noexcept {
  ::MIB_IPINTERFACE_ROW row;
  ::InitializeIpInterfaceEntry(&row);
  row.Family = family;
  row.InterfaceIndex = index;
  if (::GetIpInterfaceEntry(&row) != NO_ERROR || !row.Connected)
    return std::nullopt;
  return row.Metric;
}

std::uint32_t default_interface_of(::ADDRESS_FAMILY family) {
  ::MIB_IPFORWARD_TABLE2* table = nullptr;
  const ::DWORD code = ::GetIpForwardTable2(family, &table);
  if (code == ERROR_NOT_FOUND)
    return 0; // not one route
  if (code != NO_ERROR)
    refused(code);
  const std::uint32_t index = detail::select_default(
      std::span(table->Table, table->NumEntries), family == AF_INET6,
      [family](std::uint32_t each) { return connected_metric(family, each); });
  ::FreeMibTable(table);
  return index;
}

void WINAPI address_changed(void* watch, ::MIB_UNICASTIPADDRESS_ROW*, ::MIB_NOTIFICATION_TYPE) {
  static_cast<const change_watch*>(watch)->notify();
}
void WINAPI interface_changed(void* watch, ::MIB_IPINTERFACE_ROW*, ::MIB_NOTIFICATION_TYPE) {
  static_cast<const change_watch*>(watch)->notify();
}
void WINAPI route_changed(void* watch, ::MIB_IPFORWARD_ROW2*, ::MIB_NOTIFICATION_TYPE) {
  static_cast<const change_watch*>(watch)->notify();
}
} // namespace

std::size_t name_servers(std::span<io::ipv4_address> out) {
  const adapters now(GAA_FLAG_SKIP_UNICAST | GAA_FLAG_SKIP_FRIENDLY_NAME);
  return detail::select_name_servers(now.first(), out);
}

std::size_t name_servers(std::span<io::ipv6_address> out) {
  const adapters now(GAA_FLAG_SKIP_UNICAST | GAA_FLAG_SKIP_FRIENDLY_NAME);
  return detail::select_name_servers(now.first(), out);
}

name_settings read_name_settings() {
  // Windows' limit of a DNS name, 255 characters, and the end.
  std::array<wchar_t, 256> domain{};
  ::DWORD size = domain.size();
  if (!::GetComputerNameExW(ComputerNameDnsDomain, domain.data(), &size))
    size = 0;
  const std::wstring list = suffix_list();
  const adapters now(GAA_FLAG_SKIP_UNICAST | GAA_FLAG_SKIP_FRIENDLY_NAME);
  return detail::select_name_settings(now.first(), {domain.data(), size}, list);
}

std::uint32_t default_interface() { return default_interface_of(AF_INET); }

std::uint32_t default_interface6() { return default_interface_of(AF_INET6); }

std::uint32_t find_interface(std::string_view name) noexcept {
  std::array<wchar_t, IF_MAX_STRING_SIZE + 1> wide{};
  if (name.empty() || name.size() > IF_MAX_STRING_SIZE * std::size_t{3} || name.contains('\0'))
    return 0;
  // The last element stays zero, the name's end.
  const int length =
      ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name.data(),
                            static_cast<int>(name.size()), wide.data(), IF_MAX_STRING_SIZE);
  ::NET_LUID id{};
  ::NET_IFINDEX index = 0;
  if (length > 0 && ::ConvertInterfaceAliasToLuid(wide.data(), &id) == NO_ERROR &&
      ::ConvertInterfaceLuidToIndex(&id, &index) == NO_ERROR)
    return index;
  const auto [end, error] = std::from_chars(name.data(), name.data() + name.size(), index);
  if (error != std::errc{} || end != name.data() + name.size() ||
      ::ConvertInterfaceIndexToLuid(index, &id) != NO_ERROR)
    return 0;
  return index;
}

interface_state read_interface(std::uint32_t index, std::span<address6> out) {
  const adapters now(GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_SKIP_FRIENDLY_NAME);
  return detail::select_interface(now.first(), index, out);
}

change_watch::change_watch(callback changed, void* context) : changed_(changed), context_(context) {
  constexpr ::BOOLEAN call_at_once = TRUE;
  ::DWORD code =
      ::NotifyUnicastIpAddressChange(AF_UNSPEC, address_changed, this, call_at_once, &handles_[0]);
  if (code == NO_ERROR)
    code =
        ::NotifyIpInterfaceChange(AF_UNSPEC, interface_changed, this, call_at_once, &handles_[1]);
  if (code == NO_ERROR)
    code = ::NotifyRouteChange2(AF_UNSPEC, route_changed, this, call_at_once, &handles_[2]);
  if (code != NO_ERROR) {
    close();
    refused(code);
  }
}

void change_watch::close() noexcept {
  for (void*& handle : handles_)
    if (handle != nullptr)
      ::CancelMibChangeNotify2(std::exchange(handle, nullptr));
}

detail::system_functions& detail::functions() noexcept {
  static system_functions all;
  return all;
}

name_settings_watch::name_settings_watch(callback changed, void* context)
    : changed_(changed), context_(context) {
  // Where read_name_settings and the adapters' list have it from.
  constexpr std::array paths = {L"SYSTEM\\CurrentControlSet\\Services\\Tcpip\\Parameters",
                                L"SYSTEM\\CurrentControlSet\\Services\\Tcpip6\\Parameters",
                                L"SOFTWARE\\Policies\\Microsoft\\Windows NT\\DNSClient"};
  for (std::size_t i = 0; i < places_.size(); ++i) {
    places_[i].owner = this;
    places_[i].number = i;
    if (const ::DWORD code = watch(places_[i], paths[i]); code != ERROR_SUCCESS) {
      close();
      refused(code);
    }
  }
  changed_(context_);
}

unsigned long name_settings_watch::watch(place& at, const wchar_t* path) noexcept {
  ::HKEY key = nullptr;
  const ::DWORD code = static_cast<::DWORD>(
      detail::functions().open_key(HKEY_LOCAL_MACHINE, path, 0, KEY_NOTIFY, &key));
  if (code == ERROR_FILE_NOT_FOUND)
    return ERROR_SUCCESS;
  if (code != ERROR_SUCCESS)
    return code;
  at.key = key;
  at.event = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
  if (at.event == nullptr)
    return ::GetLastError();
  at.wait = ::CreateThreadpoolWait(
      [](::PTP_CALLBACK_INSTANCE, void* context, ::PTP_WAIT, ::TP_WAIT_RESULT) {
        auto* const written = static_cast<place*>(context);
        written->owner->written(written->number);
      },
      &at, nullptr);
  if (at.wait == nullptr)
    return ::GetLastError();
  return ask(at);
}

unsigned long name_settings_watch::ask(place& at) noexcept {
  const ::DWORD code = static_cast<::DWORD>(detail::functions().notify_change(
      static_cast<::HKEY>(at.key), TRUE,
      REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET | REG_NOTIFY_THREAD_AGNOSTIC, at.event,
      TRUE));
  if (code == ERROR_SUCCESS)
    ::SetThreadpoolWait(static_cast<::PTP_WAIT>(at.wait), at.event, nullptr);
  return code;
}

void name_settings_watch::written(std::size_t number) noexcept {
  if (closing_.load())
    return;
  // Asked before the call, so that a change during it is not lost. A key that was removed
  // cannot be watched any more.
  if (ask(places_[number]) != ERROR_SUCCESS)
    lost_.store(true);
  changed_(context_);
}

void name_settings_watch::close() noexcept {
  closing_.store(true);
  for (place& at : places_) {
    if (at.wait != nullptr) {
      auto* const wait = static_cast<::PTP_WAIT>(at.wait);
      // Twice: a call that was under way may have asked again after the first.
      for (int i = 0; i < 2; ++i) {
        ::SetThreadpoolWait(wait, nullptr, nullptr);
        ::WaitForThreadpoolWaitCallbacks(wait, TRUE);
      }
      ::CloseThreadpoolWait(wait);
    }
    if (at.key != nullptr)
      ::RegCloseKey(static_cast<::HKEY>(at.key)); // Windows sets the event a last time
    if (at.event != nullptr)
      ::CloseHandle(at.event);
    at = {};
  }
}

} // namespace vtr::iphelper
