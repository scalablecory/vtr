// The web of examples/small_web.py for a program on Windows, which has no namespaces: linked into
// an example, it stands in the place of what Windows would say of its name servers and of the
// authorities that it trusts, and answers as the servers that small_web.py describes. Everything
// is in this process and on the loopback interface; nothing of Windows' own is read or changed.
//
// It looks for the file `small_web.txt` in the directory that the program runs in. Without one
// the program is as it always is, on the computer's own network.
//
// Windows' functions are called through import pointers, which the linker takes from here instead
// of their import libraries, as hal/windows/iocp/tests/iocp_loopback_only.cpp does it.
//
// The file, which small_web.py writes, has a line for each thing, its words between spaces:
//   names ADDRESS                    where the name server is
//   trust DER                        an authority, in hexadecimal digits as all that follows
//   site SCHEME HOST ADDRESS DER KEY a server; http has `-` for its certificate and key
//   page TARGET ANSWER               of the last site: the whole answer; `*` is any other target
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/tls/testing/secure_peer.hpp>
#include <vtr/tls/testing/test_credentials.hpp>

// After vtr's headers: Windows' have macros of the names `small` and `max`.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#include <Windows.h>
#include <iphlpapi.h>
#include <wincrypt.h>

namespace {

using namespace vtr;
using net::system_network;
using bytes = std::vector<std::byte>;

[[noreturn]] void give_up(const char* why) {
  std::fprintf(stderr, "small_web: %s\n", why);
  std::fflush(stderr);
  std::_Exit(3);
}

struct site {
  std::string scheme, host;
  io::ipv4_address address;
  bytes certificate, key;
  std::map<std::string, std::string> pages; // each a whole answer, by the target asked for
};

struct small_web {
  io::ipv4_address names;
  std::vector<bytes> trusted;
  std::vector<site> sites;
};

io::ipv4_address address_of(const std::string& text) {
  ::in_addr at{};
  if (::InetPtonA(AF_INET, text.c_str(), &at) != 1 || (::ntohl(at.s_addr) >> 24) != 127)
    give_up("an address in small_web.txt is not a loopback one");
  return io::ipv4_address{::ntohl(at.s_addr)};
}

std::unique_ptr<small_web> read_web() {
  std::ifstream file("small_web.txt");
  if (!file)
    return nullptr;
  auto web = std::make_unique<small_web>();
  const auto decoded = [](const std::string& hex) {
    return tls::testing::detail::bytes_of_hex(hex);
  };
  for (std::string line; std::getline(file, line);) {
    std::istringstream words(line);
    std::string what, one, two, three, four, five;
    words >> what >> one >> two >> three >> four >> five;
    if (what == "names") {
      web->names = address_of(one);
    } else if (what == "trust") {
      web->trusted.push_back(decoded(one));
    } else if (what == "site") {
      const bool plain = four == "-";
      web->sites.push_back({.scheme = one,
                            .host = two,
                            .address = address_of(three),
                            .certificate = plain ? bytes() : decoded(four),
                            .key = plain ? bytes() : decoded(five),
                            .pages = {}});
    } else if (what == "page" && !web->sites.empty()) {
      const bytes answer = decoded(two);
      web->sites.back().pages[one].assign(reinterpret_cast<const char*>(answer.data()),
                                          answer.size());
    } else {
      give_up("a line of small_web.txt that it does not know");
    }
  }
  return web;
}

struct plain_peer {
  system_network::stream_type stream;
  // Empty when the client is gone.
  task<std::string> hear() {
    std::string heard(4096, '\0');
    const auto got =
        co_await stream.read(vtr::lease::borrow(std::as_writable_bytes(std::span(heard))));
    heard.resize(got.status ? *got.status : 0);
    co_return heard;
  }
  task<void> say(std::string text) {
    auto out = vtr::lease::borrow(std::as_writable_bytes(std::span(text)));
    out.set_region(0, static_cast<std::uint32_t>(text.size()));
    (void)co_await io::write_all(stream, std::move(out), {}, io::write_option::flush);
  }
};

// How long the body behind this head is, which web-client says in these words.
std::size_t body_of(std::string_view head) {
  constexpr std::string_view field = "\r\nContent-Length: ";
  const std::size_t at = head.find(field);
  return at == std::string_view::npos
             ? 0
             : std::strtoull(head.substr(at + field.size()).data(), nullptr, 10);
}

// Answers each request for a page once all of it is there.
task<void> talk(const site& at, auto& peer) {
  try {
    for (std::string request;;) {
      for (std::size_t end = 0; (end = request.find("\r\n\r\n")) == std::string::npos;) {
        const std::string more = co_await peer.hear();
        if (more.empty())
          co_return;
        request += more;
      }
      const std::size_t from = request.find(' ') + 1;
      const auto page = at.pages.find(request.substr(from, request.find(' ', from) - from));
      const std::string answer = page != at.pages.end() ? page->second : at.pages.at("*");
      const std::size_t head = request.find("\r\n\r\n") + 4;
      const std::size_t whole = head + body_of(request.substr(0, head));
      while (request.size() < whole) {
        const std::string more = co_await peer.hear();
        if (more.empty())
          co_return;
        request += more;
      }
      request.erase(0, whole);
      co_await peer.say(answer);
    }
  } catch (const failure&) { // the client hung up
  }
}

task<void> serve_one(system_network& net, const site& at, system_network::stream_type stream) {
  if (at.scheme == "http") {
    plain_peer peer{std::move(stream)};
    co_await talk(at, peer);
    co_return;
  }
  const auto key = tls::testing::signer::from_private(std::span(at.key).first<32>());
  if (!key)
    give_up("a key in small_web.txt is none");
  const std::array<std::span<const std::byte>, 1> chain{at.certificate};
  tls::testing::secure_peer peer(net, std::move(stream), {.chain = chain, .key = *key});
  const bool shaken = co_await peer.greet();
  if (shaken)
    co_await talk(at, peer);
  co_await peer.quiet();
}

task<void> serve(system_network& net, const site& at, system_network::listener_type door) {
  while (auto stream = co_await door.accept())
    net.loop().spawn(serve_one(net, at, std::move(*stream)));
}

// The answer to a query (RFC 1035, 4.1): the address of a site, nothing of another type, and no
// such name for the others.
std::size_t answer(std::span<const std::byte> query, const small_web& web,
                   std::span<std::byte, 512> out) {
  std::string name;
  std::size_t at = 12;
  while (at < query.size() && query[at] != std::byte{0}) {
    const auto length = static_cast<std::size_t>(query[at]);
    if (at + 1 + length >= query.size())
      return 0;
    name += name.empty() ? "" : ".";
    name.append(reinterpret_cast<const char*>(&query[at + 1]), length);
    at += 1 + length;
  }
  const std::size_t end = at + 5; // the name's end, a type and a class
  if (end + 16 > out.size() || end > query.size())
    return 0;
  const site* found = nullptr;
  for (const site& each : web.sites)
    found = each.host == name ? &each : found;
  const bool has_address = found != nullptr && query[at + 2] == std::byte{1}; // type A
  std::memcpy(out.data(), query.data(), end);
  out[2] = std::byte{0x81}; // an answer, as recursion was wished
  out[3] = found != nullptr ? std::byte{0x80} : std::byte{0x83};
  for (std::size_t count = 4; count < 12; ++count)
    out[count] = std::byte{0};
  out[5] = std::byte{1};
  if (!has_address)
    return end;
  out[7] = std::byte{1};
  const io::ipv4_address address = found->address;
  const std::array<std::uint8_t, 16> record{0xc0,
                                            12,
                                            0,
                                            1,
                                            0,
                                            1,
                                            0,
                                            0,
                                            1,
                                            44,
                                            0,
                                            4, // the name asked for, A, IN, 300 s
                                            address.octet(0),
                                            address.octet(1),
                                            address.octet(2),
                                            address.octet(3)};
  std::memcpy(&out[end], record.data(), record.size());
  return end + record.size();
}

task<void> serve_names(const small_web& web, system_network::socket_type socket) {
  std::array<std::byte, 512> asked{}, said{};
  while (true) {
    const auto query = co_await socket.receive_from(vtr::lease::borrow(asked));
    if (!query.status)
      continue;
    const std::size_t size = answer(std::span(asked).first(query.status->size), web, said);
    auto out = vtr::lease::borrow(said);
    out.set_region(0, static_cast<std::uint32_t>(size));
    if (size != 0)
      (void)co_await socket.send_to(std::move(out), query.status->source);
  }
}

// Every server at its door, and then `ready`. It never ends: the process does.
task<void> run_web(system_network& net, const small_web& web, std::atomic<bool>& ready) {
  net.loop().spawn(serve_names(web, net.bind({io::ipv6_address::mapped(web.names), 53})));
  for (const site& each : web.sites) {
    const std::uint16_t port = each.scheme == "http" ? 80 : 443;
    net.loop().spawn(serve(net, each, net.listen({io::ipv6_address::mapped(each.address), port})));
  }
  ready = true;
  ready.notify_one();
  while (true)
    (void)co_await net.loop().sleep_for(time::seconds(3600));
}

// The web, whose servers run; null without a small_web.txt. Made once, at the first question to
// Windows, and never taken down.
const small_web* the_web() {
  static std::once_flag once;
  static const small_web* web = nullptr;
  std::call_once(once, [] {
    web = read_web().release();
    if (web == nullptr)
      return;
    static std::atomic<bool> ready = false;
    std::thread([] {
      try {
        net::run([](auto& net) { return run_web(net, *web, ready); });
      } catch (const failure& e) {
        give_up(e.what());
      }
    }).detach();
    ready.wait(false);
  });
  return web;
}

// Windows' own function. Its library is loaded for that: the program may import nothing else of it.
template <class F>
F real(const wchar_t* library, const char* name) {
  const ::HMODULE from = ::LoadLibraryExW(library, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  return reinterpret_cast<F>(reinterpret_cast<void*>(::GetProcAddress(from, name)));
}

// One adapter, which has the web's name server.
::ULONG WINAPI adapters(::ULONG family, ::ULONG flags, void* reserved, ::IP_ADAPTER_ADDRESSES* out,
                        ::ULONG* size) {
  const small_web* const web = the_web();
  if (web == nullptr) {
    static const auto windows =
        real<decltype(&::GetAdaptersAddresses)>(L"iphlpapi.dll", "GetAdaptersAddresses");
    return windows(family, flags, reserved, out, size);
  }
  if (*size < sizeof(::IP_ADAPTER_ADDRESSES)) {
    *size = sizeof(::IP_ADAPTER_ADDRESSES);
    return ERROR_BUFFER_OVERFLOW;
  }
  static ::sockaddr_in server{};
  static ::IP_ADAPTER_DNS_SERVER_ADDRESS entry{};
  server.sin_family = AF_INET;
  server.sin_addr.s_addr = ::htonl(web->names.value);
  entry.Address = {.lpSockaddr = reinterpret_cast<::sockaddr*>(&server),
                   .iSockaddrLength = sizeof server};
  *out = {};
  out->OperStatus = IfOperStatusUp;
  out->IfType = IF_TYPE_ETHERNET_CSMACD;
  out->FirstDnsServerAddress = &entry;
  return ERROR_SUCCESS;
}

// The machine has no suffixes and no domain, and the place of its hosts file is empty.
::LSTATUS WINAPI registry(::HKEY key, const wchar_t* below, const wchar_t* value, ::DWORD flags,
                          ::DWORD* type, void* data, ::DWORD* size) {
  if (the_web() != nullptr)
    return ERROR_FILE_NOT_FOUND;
  static const auto windows = real<decltype(&::RegGetValueW)>(L"advapi32.dll", "RegGetValueW");
  return windows(key, below, value, flags, type, data, size);
}
::BOOL WINAPI computer_name(::COMPUTER_NAME_FORMAT kind, wchar_t* out, ::DWORD* size) {
  if (the_web() != nullptr) {
    ::SetLastError(ERROR_FILE_NOT_FOUND);
    return FALSE;
  }
  static const auto windows =
      real<decltype(&::GetComputerNameExW)>(L"kernel32.dll", "GetComputerNameExW");
  return windows(kind, out, size);
}
::UINT WINAPI system_directory(wchar_t* out, ::UINT size) {
  if (the_web() != nullptr && size >= 2) {
    out[0] = L'.';
    out[1] = L'\0';
    return 1;
  }
  static const auto windows =
      real<decltype(&::GetSystemDirectoryW)>(L"kernel32.dll", "GetSystemDirectoryW");
  return windows(out, size);
}

// A store in memory: the web's authorities as ROOT, and an empty one for the others.
::HCERTSTORE WINAPI system_store(::HCRYPTPROV_LEGACY provider, const wchar_t* name) {
  const small_web* const web = the_web();
  if (web == nullptr) {
    static const auto windows =
        real<decltype(&::CertOpenSystemStoreW)>(L"crypt32.dll", "CertOpenSystemStoreW");
    return windows(provider, name);
  }
  const ::HCERTSTORE made = ::CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, nullptr);
  if (made != nullptr && std::wstring_view(name) == L"ROOT")
    for (const bytes& each : web->trusted)
      if (!::CertAddEncodedCertificateToStore(
              made, X509_ASN_ENCODING, reinterpret_cast<const ::BYTE*>(each.data()),
              static_cast<::DWORD>(each.size()), CERT_STORE_ADD_ALWAYS, nullptr))
        give_up("an authority in small_web.txt is none");
  return made;
}

// Windows' answer when it trusts the web's authorities and nobody else: from an engine for this
// one call, never from the machine's own.
::BOOL WINAPI chain(::HCERTCHAINENGINE engine, ::PCCERT_CONTEXT cert, ::LPFILETIME at,
                    ::HCERTSTORE beside, ::PCERT_CHAIN_PARA wanted, ::DWORD flags,
                    ::LPVOID reserved, ::PCCERT_CHAIN_CONTEXT* out) {
  static const auto windows =
      real<decltype(&::CertGetCertificateChain)>(L"crypt32.dll", "CertGetCertificateChain");
  if (the_web() == nullptr)
    return windows(engine, cert, at, beside, wanted, flags, reserved, out);
  const ::HCERTSTORE trusted = system_store(0, L"ROOT");
  ::CERT_CHAIN_ENGINE_CONFIG config{};
  config.cbSize = sizeof config;
  config.dwFlags = CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL;
  config.hExclusiveRoot = trusted;
  ::HCERTCHAINENGINE own = nullptr;
  if (!::CertCreateCertificateChainEngine(&config, &own))
    give_up("Windows makes no engine for the authorities in small_web.txt");
  const ::BOOL found = windows(own, cert, at, beside, wanted, flags, reserved, out);
  ::CertFreeCertificateChainEngine(own);
  ::CertCloseStore(trusted, 0);
  return found;
}

} // namespace

extern "C" {
// The names the compiler gives the import pointers.
extern decltype(&::GetAdaptersAddresses) const web_adapters __asm__("__imp_GetAdaptersAddresses");
extern decltype(&::RegGetValueW) const web_registry __asm__("__imp_RegGetValueW");
extern decltype(&::GetComputerNameExW) const web_computer __asm__("__imp_GetComputerNameExW");
extern decltype(&::GetSystemDirectoryW) const web_directory __asm__("__imp_GetSystemDirectoryW");
extern decltype(&::CertOpenSystemStoreW) const web_store __asm__("__imp_CertOpenSystemStoreW");
decltype(&::GetAdaptersAddresses) const web_adapters = &adapters;
decltype(&::RegGetValueW) const web_registry = &registry;
decltype(&::GetComputerNameExW) const web_computer = &computer_name;
decltype(&::GetSystemDirectoryW) const web_directory = &system_directory;
decltype(&::CertOpenSystemStoreW) const web_store = &system_store;
extern decltype(&::CertGetCertificateChain)
    const web_chain __asm__("__imp_CertGetCertificateChain");
decltype(&::CertGetCertificateChain) const web_chain = &chain;
}
