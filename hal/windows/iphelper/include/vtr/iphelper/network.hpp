// What Windows knows of its network, from the IP Helper API: the name servers, the interface
// by which packets to the Internet leave, an interface's addresses, and a call when any of it
// may have changed. What a Linux host reads from /etc/resolv.conf, /proc/net, getifaddrs(3)
// and rtnetlink. Nothing here changes a setting or sends a packet.
//
// The reads may be made on any thread. Each asks Windows afresh, takes up to a few
// milliseconds and allocates, so read at start and after a change, not per request.
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>
#include <vtr/io/address.hpp>

namespace vtr::iphelper {

// Fills `out` with the name servers of the interfaces that are up, the interface with the
// lowest metric first, each server once: how many. Past `out`'s size the rest are dropped.
// Into IPv4 addresses an IPv6 server is skipped; into IPv6 ones (for a dual-stack resolver)
// an IPv4 one is mapped (::ffff:a.b.c.d) and a link-local one skipped, since the address
// alone does not say its interface: dns::parse_resolv_conf's rules. Also skipped are
// fec0:0:0:ffff::1 to ::3, which Windows reports for an interface with no IPv6 server set.
// Throws: io_failure when Windows refuses; std::bad_alloc.
std::size_t name_servers(std::span<io::ipv4_address> out);
std::size_t name_servers(std::span<io::ipv6_address> out);

// How this machine finds names, for a resolver.
struct name_settings {
  std::vector<io::ipv6_address> servers; // as name_servers gives them, IPv4 ones mapped
  // The suffixes that a short name is completed with (`printer` to printer.office.example),
  // in Windows' order. The list that a user or a policy set for the whole machine, if there
  // is one, and nothing else then. Else the machine's own domain, and then what each interface
  // has, in the order of name_servers: its connection's suffix, then its list. An interface
  // with servers and no suffix adds its servers alone. In UTF-8, each once.
  std::vector<std::string> suffixes;
  bool operator==(const name_settings&) const = default;
};
// Both, of one moment. Throws: as name_servers.
name_settings read_name_settings();

// The index of the connected interface by which IPv4 packets to the Internet leave, and the
// one for IPv6 packets. Of the routes to an address outside, the longest counts, and of
// several the one with the lowest sum of its own and its interface's metric, as when Windows
// sends. 0 when there is none. While a VPN takes all traffic, it is the VPN's interface, also
// when the VPN keeps the default route and lays two halves over it (0.0.0.0/1 and
// 128.0.0.0/1, ::/1 and 8000::/1). The neighbours on the local network are then behind
// another interface, which find_interface finds by its name. A route to a few hosts (longer
// than /24, for IPv6 than /48) does not count.
// Throws: io_failure or out_of_space when Windows refuses.
std::uint32_t default_interface();
std::uint32_t default_interface6();

// The index of the interface a user names: by the name Windows shows ("Ethernet", in UTF-8),
// else by its index in decimal. 0 when there is none.
std::uint32_t find_interface(std::string_view name) noexcept;

// An IPv6 address of an interface.
struct address6 {
  io::ipv6_address address{};
  std::uint8_t prefix = 0; // bits of it that the link shares
  bool operator==(const address6&) const = default;
};

// What an interface has now (read_interface). Addresses still being checked for a duplicate,
// or found to be one, are left out.
struct interface_state {
  std::uint32_t index = 0;            // 0: no such interface
  bool running = false;               // up, with a carrier
  io::ipv4_address address{}, mask{}; // its first IPv4 address (any: none)
  std::size_t count6 = 0;             // the IPv6 addresses written to `out`
  bool operator==(const interface_state&) const = default;
};
// Interface `index` now, with as many of its IPv6 addresses as fit in `out`. Throws:
// io_failure when Windows refuses; std::bad_alloc.
interface_state read_interface(std::uint32_t index, std::span<address6> out);

// What a watch may wake: an iocp::doorbell, or a type of the program's own.
template <class Bell>
concept bell = !std::is_const_v<Bell> && requires(Bell& on) {
  { on.ring() } noexcept;
};

// Calls `changed(context)`, or rings a bell, whenever an address, an interface or a route, of IPv4
// or IPv6, may have changed, until it is destroyed. The default interface can change with a route
// alone, and no address. The calls come on threads of Windows', and may overlap, so `changed` does
// no more than wake whoever reads again: iocp::doorbell::ring. It is also called several times on
// the constructing thread before the constructor returns, so a first read can wait for the same
// wake as the later ones.
//
// A change of the name servers alone is not reported here: name_settings_watch does that.
class change_watch {
public:
  using callback = void (*)(void* context) noexcept;
  // Rings `to`, which outlives the watch. Throws: as the other.
  template <bell Bell>
  explicit change_watch(Bell& to)
      : change_watch([](void* on) noexcept { static_cast<Bell*>(on)->ring(); },
                     __builtin_addressof(to)) {}
  // Throws: io_failure, or out_of_space, when Windows refuses to watch.
  change_watch(callback changed, void* context);
  change_watch(const change_watch&) = delete;
  change_watch& operator=(const change_watch&) = delete;
  // Waits for calls under way, and none comes after. Never from inside `changed`, which
  // would wait for itself.
  ~change_watch() { close(); }

  // For the callbacks of the source file only.
  void notify() const noexcept { changed_(context_); }

private:
  void close() noexcept;

  callback changed_;
  void* context_;
  std::array<void*, 3> handles_{}; // addresses, interfaces, routes; null: not watched
};

// The same for the settings that read_name_settings reads: calls `changed(context)`, or rings a
// bell, when a name server or a suffix may have been set. Which adapters are up, and so whose
// servers count, is change_watch's to tell: who follows the servers has both. Windows has no call
// for that, so this watches the parts of the registry where it keeps them, and changes nothing
// there. The calls come on threads of Windows' pool and may overlap, and one is made on the
// constructing thread before the constructor returns. Windows writes other things to the same
// place, the times of a lease for one, so most calls find nothing new.
//
// A list of suffixes that a policy sets is seen when it changes, or goes, but not when it comes
// to a machine that had no policy for names before.
class name_settings_watch {
public:
  using callback = void (*)(void* context) noexcept;
  // Rings `to`, which outlives the watch. Throws: as the other.
  template <bell Bell>
  explicit name_settings_watch(Bell& to)
      : name_settings_watch([](void* on) noexcept { static_cast<Bell*>(on)->ring(); },
                            __builtin_addressof(to)) {}
  // Throws: io_failure, or out_of_space, when Windows refuses to watch.
  name_settings_watch(callback changed, void* context);
  name_settings_watch(const name_settings_watch&) = delete;
  name_settings_watch& operator=(const name_settings_watch&) = delete;
  // Waits for calls under way, and none comes after. Never from inside `changed`, which
  // would wait for itself.
  ~name_settings_watch() { close(); }

  // True once Windows has stopped telling of a part of the settings, because a policy was
  // removed or for want of resources; `changed` is called for that, too. Whoever wants to hear
  // of that part again makes a new watch.
  [[nodiscard]] bool lost() const noexcept { return lost_.load(); }

  // For the callbacks of the source file only: `place` was written to.
  void written(std::size_t place) noexcept;

private:
  // One key of the registry with all below it. Null handles: it does not exist.
  struct place {
    name_settings_watch* owner = nullptr;
    std::size_t number = 0; // its own index in places_
    void* key = nullptr;
    void* event = nullptr; // set by Windows, once for each time it was asked
    void* wait = nullptr;  // the pool's, for the event
  };
  // Windows' error code. 0 also for a key that does not exist.
  unsigned long watch(place& at, const wchar_t* path) noexcept;
  // Has Windows set the event at the next change, and the pool wait for it: its error code.
  static unsigned long ask(place& at) noexcept;
  void close() noexcept;

  callback changed_;
  void* context_;
  std::atomic<bool> closing_ = false; // set once, by close(): no call asks again
  std::atomic<bool> lost_ = false;    // see lost(); set by written()
  std::array<place, 3> places_{};     // IPv4's settings, IPv6's, and the policy's
};

} // namespace vtr::iphelper
