#include "native.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <vtr/allocators/pages.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/time/tick_scale.hpp>

namespace vtr::iocp {

namespace {
// Completion keys: an operation's packet, and the timer's.
constexpr ULONG_PTR operation_key = 0;
constexpr ULONG_PTR timer_key = 1;

void* take_pages(void*, std::size_t bytes) noexcept { return alloc::pages::allocate(bytes); }
void give_pages(void*, void* memory, std::size_t bytes) noexcept {
  alloc::pages::deallocate(memory, bytes);
}

// The extension function `id` of `socket`'s provider, null when it has none.
void* extension(SOCKET socket, GUID id) noexcept {
  void* function = nullptr;
  DWORD size = 0;
  if (::WSAIoctl(socket, SIO_GET_EXTENSION_FUNCTION_POINTER, &id, sizeof id, &function,
                 sizeof function, &size, nullptr, nullptr) != 0)
    return nullptr;
  return function;
}

// A socket open only while it is asked about its provider.
struct probe_socket {
  SOCKET socket;
  int error; // why there is none, else 0
  probe_socket(int family, int type) noexcept
      : socket(::WSASocketW(family, type, 0, nullptr, 0,
                            WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT)),
        error(socket == INVALID_SOCKET ? ::WSAGetLastError() : 0) {}
  probe_socket(const probe_socket&) = delete;
  probe_socket& operator=(const probe_socket&) = delete;
  ~probe_socket() {
    if (valid())
      ::closesocket(socket);
  }
  [[nodiscard]] bool valid() const noexcept { return socket != INVALID_SOCKET; }
  // Whether this machine has no such sockets at all.
  [[nodiscard]] bool no_such_family() const noexcept {
    return error == WSAEAFNOSUPPORT || error == WSAEPFNOSUPPORT || error == WSAEPROTONOSUPPORT ||
           error == WSAESOCKTNOSUPPORT;
  }
  // Whether its handle is a file system's own (XP1_IFS_HANDLES): only then does an operation
  // that ends inside its call leave no packet.
  [[nodiscard]] bool real_handle() const noexcept {
    ::WSAPROTOCOL_INFOW info{};
    int size = sizeof info;
    return ::getsockopt(socket, SOL_SOCKET, SO_PROTOCOL_INFOW, reinterpret_cast<char*>(&info),
                        &size) == 0 &&
           (info.dwServiceFlags1 & XP1_IFS_HANDLES) != 0;
  }
};
} // namespace

namespace {
// The counter's scale (time::tick_scale::ns_mult). Windows fixes the frequency at boot, so
// it is asked for once. Threads that ask at the same time store the same value; 0 is none.
std::uint64_t counter_scale() noexcept {
  static std::atomic<std::uint64_t> kept{0};
  std::uint64_t scale = kept.load(std::memory_order_relaxed);
  if (scale == 0) [[unlikely]] {
    LARGE_INTEGER frequency;
    ::QueryPerformanceFrequency(&frequency);
    scale = time::tick_scale::from_hz(static_cast<std::uint64_t>(frequency.QuadPart)).ns_mult;
    kept.store(scale, std::memory_order_relaxed);
  }
  return scale;
}
} // namespace

time::instant monotonic_clock::now() const noexcept {
  LARGE_INTEGER count;
  ::QueryPerformanceCounter(&count);
  return time::instant{static_cast<std::int64_t>(
      time::tick_scale::mul_shift32(static_cast<std::uint64_t>(count.QuadPart), counter_scale()))};
}

io::error from_win32(std::uint32_t code) noexcept {
  switch (code) {
  case ERROR_OPERATION_ABORTED: // WSA_OPERATION_ABORTED
  case WSAECANCELLED:
    return io::error::canceled;
  case WSAECONNRESET:
  case WSAENETRESET:
  case ERROR_NETNAME_DELETED:
  case WSAESHUTDOWN:
    return io::error::connection_reset;
  case WSAECONNREFUSED:
  case ERROR_CONNECTION_REFUSED:
  case ERROR_PORT_UNREACHABLE:
    return io::error::connection_refused;
  case WSAECONNABORTED:
  case ERROR_CONNECTION_ABORTED:
    return io::error::connection_aborted;
  case WSAETIMEDOUT:
  case ERROR_SEM_TIMEOUT:
    return io::error::timed_out;
  case WSAENOTCONN:
  case ERROR_NOT_CONNECTED:
    return io::error::not_connected;
  case WSAEISCONN:
  case ERROR_CONNECTION_ACTIVE:
    return io::error::already_connected;
  case WSAEADDRINUSE:
  case ERROR_ADDRESS_ALREADY_ASSOCIATED:
    return io::error::address_in_use;
  case WSAEADDRNOTAVAIL:
  case ERROR_INVALID_NETNAME:
    return io::error::address_unavailable;
  case WSAENETUNREACH:
  case WSAENETDOWN:
  case ERROR_NETWORK_UNREACHABLE:
    return io::error::network_unreachable;
  case WSAEHOSTUNREACH:
  case ERROR_HOST_UNREACHABLE:
  case ERROR_PROTOCOL_UNREACHABLE:
    return io::error::host_unreachable;
  case WSAENOBUFS:
  case WSA_NOT_ENOUGH_MEMORY:
  case ERROR_NO_SYSTEM_RESOURCES:
  case ERROR_COMMITMENT_LIMIT:
  case ERROR_WORKING_SET_QUOTA:
    return io::error::no_buffer_space;
  case WSAEMFILE:
  case ERROR_TOO_MANY_OPEN_FILES:
    return io::error::no_descriptors;
  case WSAEMSGSIZE:
  case ERROR_MORE_DATA:
  case ERROR_INVALID_USER_BUFFER: // a datagram longer than UDP carries
    return io::error::message_too_long;
  case WSAEINVAL:
  case WSAEFAULT:
  case ERROR_INVALID_PARAMETER:
    return io::error::invalid_argument;
  case WSAENOTSOCK:
  case ERROR_INVALID_HANDLE:
    return io::error::closed;
  case WSAEOPNOTSUPP:
  case WSAEAFNOSUPPORT:
  case WSAEPROTONOSUPPORT:
  case ERROR_NOT_SUPPORTED:
  case ERROR_INVALID_FUNCTION: // a request the file system does not have
    return io::error::unsupported;
  case ERROR_DISK_FULL:
  case ERROR_HANDLE_DISK_FULL:
    return io::error::no_space;
  case ERROR_WRITE_PROTECT:
    return io::error::read_only;
  default:
    return io::error::io_failure;
  }
}
errc to_errc(windows_code code) noexcept {
  const auto number = static_cast<std::uint16_t>(code);
  return number == WSAEACCES ? errc::address_in_use : from_win32(number);
}
const char* describe_windows_code(std::uint16_t code) noexcept {
  return errc_name(to_errc(static_cast<windows_code>(code)));
}

// --- addresses ----------------------------------------------------------------------------

socket_address to_native(const io::ipv4_endpoint& ep) noexcept {
  ::sockaddr_in from{};
  from.sin_family = AF_INET;
  from.sin_port = ::htons(ep.port());
  from.sin_addr.s_addr = ::htonl(ep.address().value);
  socket_address out;
  std::memcpy(out.bytes.data(), &from, sizeof from);
  out.size = sizeof from;
  return out;
}

socket_address to_native(const io::ipv6_endpoint& ep) noexcept {
  ::sockaddr_in6 from{};
  from.sin6_family = AF_INET6;
  from.sin6_port = ::htons(ep.port());
  const auto address = ep.address();
  std::memcpy(&from.sin6_addr, address.bytes.data(), address.bytes.size());
  socket_address out;
  std::memcpy(out.bytes.data(), &from, sizeof from);
  out.size = sizeof from;
  return out;
}

template <>
io::ipv4_endpoint from_native<io::ipv4_endpoint>(std::span<const std::byte> address) noexcept {
  ::sockaddr_in from{};
  if (address.size() < sizeof from)
    return {};
  std::memcpy(&from, address.data(), sizeof from);
  if (from.sin_family != AF_INET)
    return {};
  return {{::ntohl(from.sin_addr.s_addr)}, ::ntohs(from.sin_port)};
}

template <>
io::ipv6_endpoint from_native<io::ipv6_endpoint>(std::span<const std::byte> address) noexcept {
  ::sockaddr_in6 from{};
  if (address.size() < sizeof from)
    return {};
  std::memcpy(&from, address.data(), sizeof from);
  if (from.sin6_family != AF_INET6)
    return {};
  io::ipv6_address ip;
  std::memcpy(ip.bytes.data(), &from.sin6_addr, ip.bytes.size());
  return {ip, ::ntohs(from.sin6_port)};
}

// --- the port -----------------------------------------------------------------------------

port::port() : port(io::op_page_source{nullptr, &take_pages, &give_pages}) {}

port::port(io::op_page_source pages, wait_timer timer) : table_(pages) {
  try {
    open(timer);
  } catch (const vtr::failure&) {
    close();
    throw;
  }
}

void port::open_timer() {
  timer_ = ::CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                    TIMER_MODIFY_STATE | SYNCHRONIZE);
  if (timer_ == nullptr && ::GetLastError() == ERROR_INVALID_PARAMETER)
    return; // a Windows without them: waits end with the system tick
  if (timer_ == nullptr || ::NtCreateWaitCompletionPacket(&timer_packet_, GENERIC_ALL, nullptr) < 0)
    io::raise_failure(io::error::io_failure);
}

void port::open(wait_timer timer) {
  ::WSADATA data;
  if (const int code = ::WSAStartup(MAKEWORD(2, 2), &data); code != 0)
    io::raise_failure(io::error::io_failure);
  winsock_ = true;
  port_ = ::CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1);
  if (port_ == nullptr)
    io::raise_failure(io::error::io_failure);
  if (timer == wait_timer::high_resolution)
    open_timer();
  for (const bool v6 : {false, true}) {
    const int family = v6 ? AF_INET6 : AF_INET;
    const probe_socket stream(family, SOCK_STREAM);
    const probe_socket datagram(family, SOCK_DGRAM);
    if (!stream.valid() || !datagram.valid()) {
      // For good, so only what says that IPv6 is off, and not that there is no socket just now.
      if (v6 && (stream.no_such_family() || datagram.no_such_family()))
        continue;
      io::raise_failure(io::error::io_failure);
    }
    if (!stream.real_handle() || !datagram.real_handle())
      io::raise_failure(io::error::unsupported);
    functions_[v6].connect = extension(stream.socket, WSAID_CONNECTEX);
    functions_[v6].receive_message = extension(datagram.socket, WSAID_WSARECVMSG);
    if (functions_[v6].connect == nullptr || functions_[v6].receive_message == nullptr)
      io::raise_failure(io::error::unsupported);
  }
}

void port::close() noexcept {
  for (void** handle : {&timer_packet_, &timer_, &port_})
    if (*handle != nullptr)
      ::CloseHandle(std::exchange(*handle, nullptr));
  if (std::exchange(winsock_, false))
    ::WSACleanup();
}

// How long ~port waits for what Windows has to give back.
constexpr time::duration let_go_within = time::seconds(5);

port::~port() {
  // An operation of a socket that is still open may never end: a panic says so, where the
  // wait below would last for good. It is looked for again after each turn, because a coroutine
  // that is resumed here may start one.
  const auto on_an_open_socket = [this] {
    bool any = false;
    table_.for_each_live([&](const op_slot& s) { any |= s.payload.owner != nullptr; });
    return any;
  };
  if (on_an_open_socket())
    vtr::panic("iocp: a socket is still open, with an operation under way, as its port goes: "
               "close it first");
  // Windows never writes into a buffer after the port and its slots are gone. Every
  // operation is on its way to an end: its socket is closed. So is every packet that a
  // source which is gone could not take back. Windows cancels the operations of a socket that
  // is closed and queues their packets, in microseconds. A driver that does not would keep the
  // program from ending, without a word: the bound says why, and the memory is not given back
  // while Windows may write to it. Only time in which nothing comes counts, and not before a
  // last look: what is resumed here may take long, and a debugger or the computer's sleep may
  // stop the program.
  std::uint64_t seen = stats_.packets;
  time::instant limit = monotonic_clock{}.now() + let_go_within;
  while (in_flight_ != 0 || ready_head_ != nullptr || packets_due_ != 0) {
    if (on_an_open_socket())
      vtr::panic("iocp: a coroutine that went on as its port went started another operation on "
                 "an open socket");
    const bool late = monotonic_clock{}.now() >= limit;
    const bool found = poll();
    if (found || std::exchange(seen, stats_.packets) != stats_.packets) {
      limit = monotonic_clock{}.now() + let_go_within;
      continue;
    }
    if (late)
      vtr::panic("iocp: Windows still holds an operation of a socket closed five seconds ago; a "
                 "network driver or filter does not let go of it");
    wait(limit);
  }
  close();
}

bool port::attach(native_socket socket) noexcept {
  const auto handle = reinterpret_cast<HANDLE>(socket);
  // An operation that ends inside its call reports there and queues no packet.
  return ::CreateIoCompletionPort(handle, port_, operation_key, 0) != nullptr &&
         ::SetFileCompletionNotificationModes(handle, FILE_SKIP_COMPLETION_PORT_ON_SUCCESS |
                                                          FILE_SKIP_SET_EVENT_ON_HANDLE) != 0;
}

void port::closed() noexcept {
  freed_.request_cancel(); // wakes each wait registered for a free descriptor, once
  freed_.reset();
}

void port::cancel(op_slot& s) noexcept {
  s.payload.cancel_asked = true;
  // Ended already, or its socket's close canceled it. Its completion is on its way.
  if (s.payload.ready || s.payload.owner == nullptr)
    return;
  ++stats_.cancels;
  // Fails only when the operation ended meanwhile: its packet is queued then.
  (void)::CancelIoEx(reinterpret_cast<HANDLE>(s.payload.owner->socket()), &native_of(s).overlapped);
}

void port::ended(op_slot& s, std::int64_t result) noexcept {
  ++stats_.immediate;
  s.payload.ready = true;
  s.payload.ready_next = nullptr;
  s.payload.ready_result = result;
  if (ready_tail_ != nullptr)
    ready_tail_->payload.ready_next = &s;
  else
    ready_head_ = &s;
  ready_tail_ = &s;
}

void port::deliver(op_slot& s, std::int64_t result) noexcept {
  const bool opened = s.payload.accepted != no_socket;
  if (s.payload.on_terminal != nullptr)
    result = s.payload.on_terminal(s, result);
  const bool freed = opened && s.payload.accepted == no_socket;
  if (s.payload.owner != nullptr)
    s.payload.owner->untrack(s);
  if (auto waiter = table_.complete(table_.id_of(s), result))
    waiter.resume();
  if (freed) // an accept closed the socket it had opened
    closed();
}

bool port::deliver_ready() noexcept {
  // Only what is here now: what the resumed coroutines start waits for the next pass.
  op_slot* next = std::exchange(ready_head_, nullptr);
  ready_tail_ = nullptr;
  if (next == nullptr)
    return false;
  while (next != nullptr) {
    op_slot& s = *next;
    next = s.payload.ready_next; // before the slot is freed
    deliver(s, s.payload.ready_result);
  }
  return true;
}

bool port::take(std::uint32_t milliseconds) noexcept {
  std::array<::OVERLAPPED_ENTRY, 64> entries;
  ::ULONG count = 0;
  ++stats_.dequeues;
  if (::GetQueuedCompletionStatusEx(port_, entries.data(), entries.size(), &count, milliseconds,
                                    FALSE) == 0)
    return false; // nothing in that time
  bool any = false;
  for (::ULONG i = 0; i < count; ++i) {
    const ::OVERLAPPED_ENTRY& entry = entries[i];
    if (entry.lpCompletionKey == timer_key) {
      timer_waited_ = false; // the packet object waits once per association
      armed_ = time::instant::max();
      continue;
    }
    if (entry.lpCompletionKey != operation_key) {
      --packets_due_;
      auto& source = *reinterpret_cast<packet_source*>(entry.lpCompletionKey);
      any |= source.packet(source);
      continue;
    }
    any = true;
    ++stats_.packets;
    --in_flight_;
    const auto* native = reinterpret_cast<const native_operation*>(entry.lpOverlapped);
    op_slot* s = table_.lookup(native->id);
    VTR_ASSERT(s != nullptr); // a slot is freed by its one terminal completion
    // The status the operation ended with. A warning (a datagram cut short) is a failure
    // here too: the operation's policy reads it.
    const auto status = static_cast<NTSTATUS>(native->overlapped.Internal);
    deliver(*s, status >= 0 ? static_cast<std::int64_t>(native->overlapped.InternalHigh)
                            : failed(::RtlNtStatusToDosError(status)));
  }
  return any;
}

bool port::take_ready() noexcept {
  const bool delivered = deliver_ready();
  // With nothing in Windows' hands there is nothing to ask for.
  const bool took = (in_flight_ != 0 || packets_due_ != 0) && take(0);
  return delivered || took;
}

bool port::poll() noexcept {
  const bool passed = pass_sources(false);
  const bool took = take_ready();
  return passed || took;
}

void port::serve(packet_source& source) noexcept {
  if (std::exchange(source.listed, true))
    return;
  source.next = sources_;
  sources_ = &source;
}

void port::withdraw(packet_source& source) noexcept {
  if (!std::exchange(source.listed, false))
    return;
  for (packet_source** list : {&sources_, &passing_})
    for (packet_source** at = list; *at != nullptr; at = &(*at)->next)
      if (*at == &source) {
        *at = source.next;
        return;
      }
}

bool port::pass_sources(bool blocking) noexcept {
  // Each once: one that asks to be served again waits for the next pass.
  bool any = false;
  passing_ = std::exchange(sources_, nullptr);
  while (passing_ != nullptr) {
    packet_source& source = *passing_;
    passing_ = source.next; // before pass() lists it again
    source.listed = false;
    any |= source.pass(source, blocking);
  }
  return any;
}

bool port::arm(time::instant deadline) noexcept {
  if (timer_ == nullptr)
    return false;
  if (deadline != armed_) {
    // Relative, in 100 ns units, rounded up so it is never early.
    const std::int64_t left = std::max<std::int64_t>(0, (deadline - monotonic_clock{}.now()).ns);
    LARGE_INTEGER due;
    due.QuadPart = -(left / 100 + 1);
    ++stats_.timer_arms;
    if (::SetWaitableTimerEx(timer_, &due, 0, nullptr, nullptr, nullptr, 0) == 0)
      return false;
    armed_ = deadline;
  }
  if (!timer_waited_) {
    BOOLEAN signaled = FALSE;
    if (::NtAssociateWaitCompletionPacket(timer_packet_, port_, timer_,
                                          reinterpret_cast<void*>(timer_key), nullptr, 0, 0,
                                          &signaled) < 0)
      return false;
    timer_waited_ = true;
  }
  return true;
}

void port::wait(time::instant deadline) noexcept {
  if (ready_head_ != nullptr) {
    poll();
    return;
  }
  if (sources_ != nullptr) {
    source_deadline_ = time::instant::max();
    if (pass_sources(true)) {
      take_ready(); // a source that always has something does not starve the sockets
      return;
    }
    deadline = std::min(deadline, source_deadline_);
  }
  if (deadline == time::instant::max()) {
    take(INFINITE);
    return;
  }
  const time::duration left = deadline - monotonic_clock{}.now();
  if (left.ns <= 0) {
    poll();
    return;
  }
  if (arm(deadline)) {
    take(INFINITE);
    return;
  }
  // Without the timer: a wait's own timeout, which Windows rounds to its 15.6 ms tick.
  constexpr std::int64_t longest = 60'000;
  take(static_cast<std::uint32_t>(std::min(left.ns / 1'000'000 + 1, longest)));
}

// --- sockets ------------------------------------------------------------------------------

void socket_handle::close() noexcept {
  if (!valid())
    return;
  if (ops_ != nullptr) {
    for (op_slot* s = std::exchange(ops_, nullptr); s != nullptr;) {
      s->payload.socket_closed = true;
      s->payload.owner = nullptr;
      s = std::exchange(s->payload.op_next, nullptr);
    }
    (void)::CancelIoEx(reinterpret_cast<HANDLE>(socket_), nullptr);
  }
  ::closesocket(socket_);
  socket_ = no_socket;
  port_->closed();
}

void socket_handle::take(socket_handle& o) noexcept {
  port_ = o.port_;
  socket_ = std::exchange(o.socket_, no_socket);
  ops_ = std::exchange(o.ops_, nullptr);
  output_ = std::exchange(o.output_, write_side::open);
  for (op_slot* s = ops_; s != nullptr; s = s->payload.op_next)
    s->payload.owner = this;
}

void socket_handle::track(op_slot& s) noexcept {
  s.payload.owner = this;
  s.payload.op_next = ops_;
  ops_ = &s;
}

void socket_handle::untrack(op_slot& s) noexcept {
  // A socket has a read and a write in flight, seldom more.
  op_slot** at = &ops_;
  while (*at != &s)
    at = &(*at)->payload.op_next;
  *at = s.payload.op_next;
  s.payload.owner = nullptr;
  s.payload.op_next = nullptr;
}

} // namespace vtr::iocp
