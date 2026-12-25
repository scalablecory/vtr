// Names to addresses as this Linux system sees them: its name servers (/etc/resolv.conf) and
// its hosts file (/etc/hosts), over io_uring (decision 0248 item 10).
//
//   dns::system_resolver resolver(ring, loop, chance);
//   const auto found = co_await resolver.resolve("www.example.com", dns::family::ipv4,
//                                                time::seconds(4));
//
// A lookup answers from the first of these that knows: the text itself, if it is an address;
// `localhost` and the names under it, which are this machine; the hosts file; then the
// servers, with dns::resolver's memory. A name under .local is refused with `local_name`, and
// one under .invalid or .onion does not exist (hosts.hpp).
//
// Both files are read when the object is made. A lookup looks at most once a second whether
// they are still the same, by their time, size and number, and reads what is new: short system
// calls that block the loop, as slow as the disk is where /etc is not in memory. The hosts
// file is searched from its start for each lookup.
//
// The object belongs to its executor's core, and outlives its lookups (asserted).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dns/files_error.hpp>
#include <vtr/dns/host_text.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/dns/server_order.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/within.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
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

// The resolver, with its sockets, its buffers and the two files' text.
class system_resolver {
public:
  static constexpr std::size_t max_file = 8 * 1024 * 1024; // of each file: 8 MiB
  static constexpr time::duration look_again_after = time::seconds(1);

  // `chance` is read once, here. `ring` and `loop` outlive the object; `files` are copied.
  // Throws: io_failure or out_of_space (files_error) for a file that is there and cannot be
  // read or is too long, and for a `chance` without random numbers; what opening an IPv6
  // socket throws, so that a system without them is found out here; std::bad_alloc.
  template <random::entropy_source Chance>
  system_resolver(uring::ring& ring, exec::executor& loop, Chance& chance,
                  const system_files& files = {})
      : system_resolver(ring, loop, key_from(chance), files) {}
  system_resolver(const system_resolver&) = delete;
  system_resolver& operator=(const system_resolver&) = delete;
  ~system_resolver();

  // The addresses of `host`, whose text is copied here. How it ended is `code`, and a failure
  // to find an address is no exception. Throws: out_of_space for a frame; std::bad_alloc, when
  // there is a new hosts file and no memory for it.
  vtr::task<result> resolve(std::string_view host, family kind, io::cancel_token stop = {}) {
    return look_up(host_text(host), record_type(kind), stop);
  }
  // At most `limit` long: `timed_out` then, and `canceled` when `stop` came first. Awaited at
  // once.
  auto resolve(std::string_view host, family kind, time::duration limit,
               io::cancel_token stop = {}) {
    return io::within(*loop_, limit, stop,
                      [&](io::cancel_token either) { return resolve(host, kind, either); });
  }
  // The form that dns::connector calls, with type_a or type_aaaa.
  vtr::task<result> resolve(const char* host, std::uint16_t type, io::cancel_token stop) {
    return look_up(host_text(host ? std::string_view(host) : std::string_view()), type, stop);
  }

  // Reads both files now, new or not. Throws as the constructor does for them, and then the
  // old answers stay.
  void reload();
  // Forgets what the servers said, and which of them were silent: for a network that is back.
  void flush() noexcept { resolver_.flush(); }

  // The servers in the order of the file, IPv4 ones mapped (::ffff:a.b.c.d); three at most.
  // Without any `nameserver` line it is this machine, 127.0.0.1 (resolv.conf(5)).
  [[nodiscard]] std::span<const io::ipv6_endpoint> servers() const noexcept {
    return std::span(servers_).first(server_count_);
  }
  [[nodiscard]] const resolver_stats& stats() const noexcept { return resolver_.stats(); }
  [[nodiscard]] const system_files_stats& files_stats() const noexcept { return files_stats_; }

private:
  using sockets_type = uring::legacy::udp6_socket_source;
  using streams_type = uring::legacy::tcp6_stream_source;
  using resolver_type =
      resolver<sockets_type, exec::executor, 8, alloc::default_pool, streams_type, silent_last>;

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

  void look_at_files();
  void read_again(file& known, files_error unreadable);
  void take_servers() noexcept;
  vtr::task<result> look_up(host_text host, std::uint16_t type, io::cancel_token stop);

  exec::executor* loop_;
  file servers_file_, hosts_file_;
  time::instant looked_; // when the files were looked at last
  system_files_stats files_stats_;
  std::array<io::ipv6_endpoint, resolver_type::max_servers> servers_{};
  std::size_t server_count_ = 0;
  unsigned lookups_ = 0; // under way
  sockets_type sockets_;
  streams_type streams_;
  // An answer over TCP has to fit into one of them; over UDP it is 512 bytes at most.
  paged_buffer_pool<> buffers_{4096};
  resolver_type resolver_;
};

} // namespace vtr::dns
