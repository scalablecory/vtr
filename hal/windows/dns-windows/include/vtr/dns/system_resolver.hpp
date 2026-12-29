// Names to addresses as this Windows system sees them: the name servers and the suffixes of its
// network adapters, and its hosts file, over a completion port (decision 0248 item 10).
//
//   dns::system_resolver resolver(port, loop, chance);
//   const auto found = co_await resolver.resolve("www.example.com", dns::family::ipv4,
//                                                time::seconds(4));
//
// A lookup answers from the first of these that knows: the text itself, if it is an address;
// `localhost` and the names under it, which are this machine; the hosts file; then the
// servers, with dns::resolver's memory. A name without a dot is completed with the system's
// suffixes, and `found.full_name()` says which name it was (searching_resolver.hpp). A name
// under .local is refused with `local_name`, unless it is under one of those suffixes, as
// files.corp.local under corp.local. One under .invalid or .onion does not exist (hosts.hpp).
//
// It does not go through Windows' own lookup, the DNS Client service, and so knows neither its
// memory nor its rules for single domains, which a VPN may set, and asks nobody on the local
// network.
//
// The system is asked for all of it when the object is made. A lookup looks at most once a
// second whether the hosts file is still the same, by its times and size, and asks for the
// servers and suffixes again when the network or they may have changed, or after ten seconds,
// for what Windows did not tell. That question blocks the loop for up to a few milliseconds.
//
// A hosts file over 4 KiB, a blocking list say, gets a table of its names (hosts_table.hpp), so
// that a lookup costs the same however long it is. The lookups that find it new, and the first
// ones after the object is made, wait until it is read and its table made, in steps of some ten
// microseconds, or as slow as the disk is, with the executor's other work between them.
//
// Without IPv6 on this machine the sockets are IPv4 ones, and IPv6 servers are left out. That
// is found out once, when the object is made.
//
// The object belongs to its executor's core, and outlives its lookups (asserted).
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dns/files_error.hpp>
#include <vtr/dns/followed_hosts.hpp>
#include <vtr/dns/host_text.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/dns/searching_resolver.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/iocp/net.hpp>
#include <vtr/iocp/port.hpp>
#include <vtr/iphelper/network.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/time/time.hpp>

namespace vtr::dns {

// Where a system_resolver has the system's settings from; a test names its own.
struct system_files {
  // The hosts file's path in UTF-8. Empty: the one in Windows' own directory. A file that does
  // not exist has nothing in it.
  std::string_view hosts{};
  // Gives the servers and suffixes, and throws as read_name_settings does.
  iphelper::name_settings (*names)() = &iphelper::read_name_settings;
};

// The hosts file, open to be read; without a file there is nothing in it. A part of
// system_resolver.
class system_file {
public:
  // Which file it is, in Windows' 100 ns: all zero for none.
  struct identity {
    std::uint64_t size = 0, created = 0, written = 0;
    friend bool operator==(const identity&, const identity&) = default;
  };
  // Of the file at the path now; all zero when there is none, or it cannot be asked.
  static identity look_at(const std::wstring& path) noexcept;

  system_file() noexcept = default;
  // Throws: io_failure (files_error::hosts_unreadable) for a file that is there and cannot be
  // opened.
  explicit system_file(const std::wstring& path);
  system_file(system_file&& from) noexcept
      : was(from.was), handle_(std::exchange(from.handle_, nullptr)) {}
  system_file& operator=(system_file&& from) noexcept {
    std::swap(was, from.was);
    std::swap(handle_, from.handle_);
    return *this;
  }
  ~system_file();

  // The next bytes, 0 at the end. Throws: io_failure (files_error::hosts_unreadable).
  std::size_t read(std::span<char> into);

  identity was{}; // as it was before it was opened, so that a change since is seen later

private:
  void* handle_ = nullptr; // a HANDLE; null for no file
};

// What it is made of.
using system_resolver_base = searching_resolver<io::legacy_socket_source<iocp::udp6_socket_source>,
                                                io::legacy_socket_source<iocp::udp_socket_source>,
                                                io::legacy_stream_source<iocp::tcp6_stream_source>,
                                                io::legacy_stream_source<iocp::tcp_stream_source>,
                                                exec::executor, system_file>;

// The resolver, with its sockets, its buffers and the hosts file's text. Its calls are those of
// machine_resolver.hpp: `resolve`, which gives a system_result, `flush`, `servers` and `stats`.
// `resolve` throws std::bad_alloc too, when it asks the system again and there is no memory.
// Without memory for a new hosts file the old names stay, and it is counted as one that cannot
// be read; without memory for the table alone a lookup searches the text whole.
// Without any name server a lookup that needs one ends with `no_servers`.
class system_resolver : public system_resolver_base {
public:
  static constexpr std::size_t max_file = followed_hosts<system_file>::max_file; // 8 MiB
  static constexpr time::duration look_again_after = time::seconds(1);
  static constexpr time::duration ask_again_after = time::seconds(10);

  // `chance` is read once, here. `port` and `loop` outlive the object; `files` are copied.
  // Throws: io_failure or out_of_space (files_error) for a hosts file that is there and cannot
  // be read or is too long, and for a `chance` without random numbers; io_failure or
  // out_of_space when Windows refuses the question for its servers; what opening a socket
  // throws, when neither an IPv6 nor an IPv4 one can be opened; std::bad_alloc.
  template <random::entropy_source Chance>
  system_resolver(iocp::port& port, exec::executor& loop, Chance& chance,
                  const system_files& files = {})
      : system_resolver(port, loop, key_from(chance), files) {}

  // Asks for the servers and suffixes and reads the hosts file now, new or not, to its end; the
  // table of a long one is made by the next lookups. Throws as the constructor does for them,
  // and then the old answers stay.
  void reload();

  // Whether a name server or a suffix that somebody sets is seen within a second. When it is
  // false, because Windows refused to tell of them or has stopped, within ten.
  [[nodiscard]] bool watching() const noexcept { return names_watch_ && !names_watch_->lost(); }

private:
  template <class, class, io::timer_service, class, class>
  friend class machine_resolver;
  template <class, class, class, class, io::timer_service, class>
  friend class searching_resolver;

  system_resolver(iocp::port& port, exec::executor& loop, const random::key& secret,
                  const system_files& files);

  void ask_again();
  void open_hosts_again();
  void take(const iphelper::name_settings& now) noexcept;
  // For searching_resolver.
  void look_again();
  vtr::task<system_result> look_up(host_text host, std::uint16_t type, io::cancel_token stop);

  iphelper::name_settings (*names_)();
  std::wstring hosts_path_;
  time::instant looked_; // when the hosts file was looked at last
  time::instant asked_;  // when Windows was asked for the servers last
  // Rung on a thread of Windows' when the network or its servers may have changed, and cleared
  // by the loop before it asks. The watches go first, so that nobody rings it after.
  struct flag {
    std::atomic<bool> up = false;
    void ring() noexcept { up.store(true); }
  } changed_;
  iphelper::change_watch network_watch_;
  std::optional<iphelper::name_settings_watch> names_watch_; // empty: Windows refused it
};

} // namespace vtr::dns
