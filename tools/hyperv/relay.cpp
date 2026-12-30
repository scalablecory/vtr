// A Windows program that lets a client in WSL reach the test VM, which WSL has no route to:
// one TCP connection, or the datagrams of one UDP socket, between an address of the VM and
// this program's standard input and output. relay.py builds and starts it.
//
//   relay SECONDS tcp|udp ADDRESS PORT
//   relay SECONDS interface ADDRESS    prints the index of the interface that leads there
//
// It never listens or binds, so Windows' firewall has nothing to ask. ADDRESS is one that a
// VM on the Default Switch may have: in 172.16.0.0/12, or link-local IPv6 with the index of its
// interface (fe80::1%23). A datagram is preceded by its length in two bytes, the low one first.
// Exit status: 0 when either side ended, 1 for a use or an address it refuses, 2 when it did
// not connect, 3 when the connection broke, 4 when SECONDS had passed.
#include <winsock2.h>
#include <ws2tcpip.h>

#include <iphlpapi.h>
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <thread>

namespace {

constexpr int seconds_max = 12 * 60 * 60; // the longest that a machine of the runner lives
constexpr int datagram_max = 65535;

[[noreturn]] void leave(int status) { ExitProcess(static_cast<UINT>(status)); }

[[noreturn]] void refuse(const char* why) {
  std::fprintf(stderr, "relay: %s\n", why);
  leave(1);
}

// Fills `out`, or returns false at the end of the input.
bool read_all(char* out, DWORD size) {
  const HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
  for (DWORD got = 0; size != 0; out += got, size -= got)
    if (!ReadFile(in, out, size, &got, nullptr) || got == 0)
      return false;
  return true;
}

void write_all(const char* data, DWORD size) {
  const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
  for (DWORD put = 0; size != 0; data += put, size -= put)
    if (!WriteFile(out, data, size, &put, nullptr))
      leave(0); // nobody reads any more
}

// `text` as an address that a VM on the Default Switch may have.
sockaddr_storage parse_address(const char* text, unsigned short port, int& size) {
  sockaddr_storage out{};
  auto& v4 = reinterpret_cast<sockaddr_in&>(out);
  if (inet_pton(AF_INET, text, &v4.sin_addr) == 1) {
    if ((ntohl(v4.sin_addr.s_addr) & 0xfff00000u) != 0xac100000u)
      refuse("not in 172.16.0.0/12");
    v4.sin_family = AF_INET;
    v4.sin_port = htons(port);
    size = sizeof v4;
    return out;
  }
  char bare[INET6_ADDRSTRLEN] = {};
  const char* const zone = std::strchr(text, '%');
  auto& v6 = reinterpret_cast<sockaddr_in6&>(out);
  if (zone == nullptr || zone - text >= static_cast<long long>(sizeof bare))
    refuse("not an address with an interface");
  std::memcpy(bare, text, static_cast<std::size_t>(zone - text));
  if (inet_pton(AF_INET6, bare, &v6.sin6_addr) != 1 || !IN6_IS_ADDR_LINKLOCAL(&v6.sin6_addr))
    refuse("not a link-local address");
  v6.sin6_family = AF_INET6;
  v6.sin6_port = htons(port);
  v6.sin6_scope_id = std::strtoul(zone + 1, nullptr, 10);
  if (v6.sin6_scope_id == 0)
    refuse("not an interface's index");
  size = sizeof v6;
  return out;
}

void send_all(SOCKET to, const char* data, int size) {
  while (size > 0) {
    const int sent = send(to, data, size, 0);
    if (sent <= 0)
      leave(3);
    data += sent;
    size -= sent;
  }
}

void stream(SOCKET vm) {
  std::thread([vm] {
    static char out[65536];
    DWORD got = 0;
    while (ReadFile(GetStdHandle(STD_INPUT_HANDLE), out, sizeof out, &got, nullptr) && got != 0)
      send_all(vm, out, static_cast<int>(got));
    shutdown(vm, SD_SEND);
  }).detach();
  static char in[65536];
  int got = 0;
  while ((got = recv(vm, in, sizeof in, 0)) > 0)
    write_all(in, static_cast<DWORD>(got));
  leave(got == 0 ? 0 : 3);
}

void datagrams(SOCKET vm) {
  std::thread([vm] {
    static char out[datagram_max];
    unsigned char size[2];
    while (read_all(reinterpret_cast<char*>(size), sizeof size)) {
      const DWORD length = size[0] | size[1] << 8;
      if (!read_all(out, length))
        break;
      send(vm, out, static_cast<int>(length), 0); // a lost datagram is a lost datagram
    }
    leave(0);
  }).detach();
  static char in[2 + datagram_max];
  for (;;) {
    const int got = recv(vm, in + 2, datagram_max, 0);
    if (got < 0 && WSAGetLastError() == WSAECONNRESET)
      continue; // a port unreachable for an earlier datagram
    if (got < 0)
      leave(3);
    in[0] = static_cast<char>(got & 0xff);
    in[1] = static_cast<char>(got >> 8);
    write_all(in, static_cast<DWORD>(2 + got));
  }
}

} // namespace

int main(int count, char** words) {
  const int seconds = count > 1 ? std::atoi(words[1]) : 0;
  if (count < 4 || seconds < 1 || seconds > seconds_max)
    refuse("SECONDS tcp|udp ADDRESS PORT, or SECONDS interface ADDRESS");
  std::thread([seconds] {
    Sleep(static_cast<DWORD>(seconds) * 1000);
    leave(4);
  }).detach();
  WSADATA started;
  if (WSAStartup(MAKEWORD(2, 2), &started) != 0)
    leave(2);
  int size = 0;
  if (count == 4 && std::strcmp(words[2], "interface") == 0) {
    sockaddr_storage address = parse_address(words[3], 0, size);
    DWORD index = 0;
    if (GetBestInterfaceEx(reinterpret_cast<sockaddr*>(&address), &index) != NO_ERROR)
      leave(2);
    std::printf("%lu\n", index);
    return 0;
  }
  const bool udp = std::strcmp(words[2], "udp") == 0;
  const int port = count == 5 ? std::atoi(words[4]) : 0;
  if (port < 1 || port > 65535 || (!udp && std::strcmp(words[2], "tcp") != 0))
    refuse("not a protocol or a port");
  const sockaddr_storage address = parse_address(words[3], static_cast<unsigned short>(port), size);
  const SOCKET vm = socket(address.ss_family, udp ? SOCK_DGRAM : SOCK_STREAM, 0);
  if (vm == INVALID_SOCKET || connect(vm, reinterpret_cast<const sockaddr*>(&address), size) != 0)
    leave(2);
  if (udp)
    datagrams(vm);
  const BOOL now = TRUE;
  setsockopt(vm, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&now), sizeof now);
  stream(vm);
}
