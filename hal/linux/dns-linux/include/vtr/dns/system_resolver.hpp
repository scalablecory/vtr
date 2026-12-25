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
// .local is refused with `local_name`, unless the search line has its domain, and one under
// .invalid or .onion does not exist (hosts.hpp).
//
// Both files are read when the object is made. A lookup looks at most once a second whether
// they are still the same, by their time, size and number, and reads what is new: short system
// calls that block the loop, as slow as the disk is where /etc is not in memory. The hosts
// file is searched from its start for each name that is looked for.
//
// Without IPv6 on this machine the sockets are IPv4 ones, and IPv6 servers are left out. That
// is found out once, when the object is made.
//
// The object belongs to its executor's core, and outlives its lookups (asserted).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dns/files_error.hpp>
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

// What a system_resolver saw of its files, both together.
struct system_files_stats {
  std::uint64_t read = 0;   // times that a file was new and was read, the first times too
  std::uint64_t failed = 0; // times that a new one could not be: the old answers stay
};

// What it is made of.
using system_resolver_base =
    searching_resolver<uring::legacy::udp6_socket_source, uring::legacy::udp_socket_source,
                       uring::legacy::tcp6_stream_source, uring::legacy::tcp_stream_source,
                       exec::executor>;

// The resolver, with its sockets, its buffers and the two files' text. Its calls are those of
// machine_resolver.hpp: `resolve`, which gives a system_result, `flush`, `servers` and `stats`.
// `resolve` throws std::bad_alloc too, when there is a new hosts file and no memory for it.
// Without any `nameserver` line the server is this machine, 127.0.0.1 (resolv.conf(5)).
class system_resolver : public system_resolver_base {
public:
  static constexpr std::size_t max_file = 8 * 1024 * 1024; // of each file: 8 MiB
  static constexpr time::duration look_again_after = time::seconds(1);

  // `chance` is read once, here. `ring` and `loop` outlive the object; `files` are copied.
  // Throws: io_failure or out_of_space (files_error) for a file that is there and cannot be
  // read or is too long, and for a `chance` without random numbers; what opening a socket
  // throws, when neither an IPv6 nor an IPv4 one can be opened; std::bad_alloc.
  template <random::entropy_source Chance>
  system_resolver(uring::ring& ring, exec::executor& loop, Chance& chance,
                  const system_files& files = {})
      : system_resolver(ring, loop, key_from(chance), files) {}

  // Reads both files now, new or not. Throws as the constructor does for them, and then the
  // old answers stay.
  void reload();
  [[nodiscard]] const system_files_stats& files_stats() const noexcept { return files_stats_; }

private:
  template <class, class, io::timer_service>
  friend class machine_resolver;
  template <class, class, class, class, io::timer_service>
  friend class searching_resolver;

  // Which file a text was read from: all zero for none.
  struct identity {
    std::uint64_t device = 0, number = 0, size = 0;
    std::int64_t written_ns = 0, changed_ns = 0;
    friend bool operator==(const identity&, const identity&) = default;
  };
  struct file {
    std::string path;
    identity was{};
    std::string text{};
  };
  template <random::entropy_source Chance>
  static random::key key_from(Chance& chance) {
    random::key made{0, 0};
    if (!random::make_key(chance, made))
      raise<io_failure>(files_error::no_chance);
    return made;
  }
  system_resolver(uring::ring& ring, exec::executor& loop, const random::key& secret,
                  const system_files& files);

  // Of the file at the path now; all zero when there is none, or it cannot be asked.
  static identity look_at(const std::string& path) noexcept;
  // The file at the path. Throws as reload does.
  static file read(const std::string& path, files_error unreadable);

  void read_again(file& known, files_error unreadable);
  void take_settings() noexcept;
  // For searching_resolver.
  void look_again();
  [[nodiscard]] std::string_view hosts_text() const noexcept { return hosts_file_.text; }
  vtr::task<system_result> look_up(host_text host, std::uint16_t type, io::cancel_token stop);

  file servers_file_, hosts_file_;
  time::instant looked_; // when the files were looked at last
  system_files_stats files_stats_;
};

} // namespace vtr::dns
