// Names to addresses as this Linux system sees them: its name servers and search list
// (/etc/resolv.conf) and its hosts file (/etc/hosts), over io_uring (decision 0248 item 10).
//
//   dns::system_resolver resolver(ring, loop, chance);
//   const auto found = co_await resolver.resolve("www.example.com", dns::family::ipv4,
//                                                time::seconds(4));
//
// A lookup answers from the first of these that knows: the text itself, if it is an address;
// `localhost` and the names under it, which are this machine; the hosts file; then the
// servers, with dns::resolver's memory. A name without a dot is completed from the `search`
// line, and `found.full_name()` says which name it was (searching_resolver.hpp). A name under
// .local is refused with `local_name`, unless it is under a domain of the `search` line, as
// db.shop.svc.cluster.local under cluster.local. One under .invalid or .onion does not exist
// (hosts.hpp).
//
// Both files are read when the object is made. A lookup looks at most once a second whether
// they are still the same, by their time, size and number, and reads what is new: short system
// calls that block the loop, as slow as the disk is where /etc is not in memory. A hosts file
// over 4 KiB, a blocking list say, gets a table of its names (hosts_table.hpp), so that a
// lookup costs the same however long it is. The lookups that find it new, and the first ones
// after the object is made, wait until it is read and its table made, in steps of some ten
// microseconds with the executor's other work between them.
//
// Without IPv6 on this machine the sockets are IPv4 ones, and IPv6 servers are left out. That
// is found out once, when the object is made.
//
// The object belongs to its executor's core, and outlives its lookups (asserted).
#pragma once

#include <cstddef>
#include <cstdint>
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
#include <vtr/random/entropy.hpp>
#include <vtr/time/time.hpp>
#include <vtr/uring/legacy.hpp>

namespace vtr::dns {

// Which files a system_resolver reads. One that does not exist has nothing in it.
struct system_files {
  std::string_view servers = "/etc/resolv.conf";
  std::string_view hosts = "/etc/hosts";
};

// A file of the system's, open to be read; without a file there is nothing in it. A part of
// system_resolver.
class system_file {
public:
  // Which file it is: all zero for none.
  struct identity {
    std::uint64_t device = 0, number = 0, size = 0;
    std::int64_t written_ns = 0, changed_ns = 0;
    friend bool operator==(const identity&, const identity&) = default;
  };
  // Of the file at the path now; all zero when there is none, or it cannot be asked.
  static identity look_at(const std::string& path) noexcept;

  system_file() noexcept = default;
  // Throws: io_failure (`unreadable`) for a file that is there and cannot be opened.
  system_file(const std::string& path, files_error unreadable);
  system_file(system_file&& from) noexcept
      : was(from.was), fd_(std::exchange(from.fd_, -1)), unreadable_(from.unreadable_) {}
  system_file& operator=(system_file&& from) noexcept {
    std::swap(was, from.was);
    std::swap(fd_, from.fd_);
    std::swap(unreadable_, from.unreadable_);
    return *this;
  }
  ~system_file();

  // The next bytes, 0 at the end. Throws: io_failure (`unreadable`).
  std::size_t read(std::span<char> into);

  identity was{}; // as it was before it was opened, so that a change since is seen later

private:
  int fd_ = -1;
  files_error unreadable_ = files_error::hosts_unreadable;
};

// What it is made of.
using system_resolver_base =
    searching_resolver<uring::legacy::udp6_socket_source, uring::legacy::udp_socket_source,
                       uring::legacy::tcp6_stream_source, uring::legacy::tcp_stream_source,
                       exec::executor, system_file>;

// The resolver, with its sockets, its buffers and the two files' text. Its calls are those of
// machine_resolver.hpp: `resolve`, which gives a system_result, `flush`, `servers` and `stats`.
// `resolve` throws std::bad_alloc too, when the servers' file is new and there is no memory for
// it. Without memory for a new hosts file the old names stay, and it is counted as one that
// cannot be read; without memory for the table alone a lookup searches the text whole.
// Without any `nameserver` line the server is this machine, 127.0.0.1 (resolv.conf(5)).
class system_resolver : public system_resolver_base {
public:
  static constexpr std::size_t max_file = followed_hosts<system_file>::max_file; // of each: 8 MiB
  static constexpr time::duration look_again_after = time::seconds(1);

  // `chance` is read once, here. `ring` and `loop` outlive the object; `files` are copied.
  // Throws: io_failure or out_of_space (files_error) for a file that is there and cannot be
  // read or is too long, and for a `chance` without random numbers; what opening a socket
  // throws, when neither an IPv6 nor an IPv4 one can be opened; std::bad_alloc.
  template <random::entropy_source Chance>
  system_resolver(uring::ring& ring, exec::executor& loop, Chance& chance,
                  const system_files& files = {})
      : system_resolver(ring, loop, key_from(chance), files) {}

  // Reads both files now, new or not, to their end: 2 ms for a hosts file of 4 MB, whose table
  // the next lookups make. Throws as the constructor does for them, and then the old answers
  // stay.
  void reload();

private:
  template <class, class, io::timer_service, class, class>
  friend class machine_resolver;
  template <class, class, class, class, io::timer_service, class>
  friend class searching_resolver;

  // The servers' file as it was read last.
  struct servers_text {
    system_file::identity was{};
    std::string text{};
  };
  system_resolver(uring::ring& ring, exec::executor& loop, const random::key& secret,
                  const system_files& files);

  // Throws as reload does.
  [[nodiscard]] servers_text read_servers() const;

  void read_servers_again();
  void open_hosts_again();
  void take_settings() noexcept;
  // For searching_resolver.
  void look_again();
  vtr::task<system_result> look_up(host_text host, std::uint16_t type, io::cancel_token stop);

  std::string servers_path_, hosts_path_;
  servers_text servers_;
  time::instant looked_; // when the files were looked at last
};

} // namespace vtr::dns
