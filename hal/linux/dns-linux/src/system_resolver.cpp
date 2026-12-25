// system_resolver over stat(2), open(2) and read(2); contract in vtr/dns/system_resolver.hpp.
#include <vtr/dns/system_resolver.hpp>

#include <array>
#include <cerrno>
#include <fcntl.h>
#include <span>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vtr/dns/resolv_conf.hpp>
#include <vtr/dns/search_list.hpp>
#include <vtr/io/address.hpp>

namespace vtr::dns {

namespace {

std::int64_t nanoseconds(const ::timespec& at) noexcept {
  return std::int64_t{at.tv_sec} * 1'000'000'000 + at.tv_nsec;
}

} // namespace

system_file::identity system_file::look_at(const std::string& path) noexcept {
  struct ::stat is{};
  if (::stat(path.c_str(), &is) != 0)
    return {};
  return {.device = is.st_dev,
          .number = is.st_ino,
          .size = static_cast<std::uint64_t>(is.st_size),
          .written_ns = nanoseconds(is.st_mtim),
          .changed_ns = nanoseconds(is.st_ctim)};
}

// Opened without waiting, should a pipe be where the file was.
system_file::system_file(const std::string& path, files_error unreadable)
    : was(look_at(path)), fd_(::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK)),
      unreadable_(unreadable) {
  if (fd_ >= 0)
    return;
  if (errno != ENOENT && errno != ENOTDIR)
    raise<io_failure>(unreadable);
  was = {};
}

system_file::~system_file() {
  if (fd_ >= 0)
    ::close(fd_);
}

std::size_t system_file::read(std::span<char> into) {
  if (fd_ < 0)
    return 0;
  while (true) {
    const ::ssize_t got = ::read(fd_, into.data(), into.size());
    if (got >= 0)
      return static_cast<std::size_t>(got);
    if (errno != EINTR)
      raise<io_failure>(unreadable_);
  }
}

system_resolver::system_resolver(uring::ring& ring, exec::executor& loop, const random::key& secret,
                                 const system_files& files)
    : system_resolver_base(loop,
                           {uring::legacy::udp6_socket_source(uring::udp6_socket_source{&ring}),
                            uring::legacy::udp_socket_source(uring::udp_socket_source{&ring})},
                           {uring::legacy::tcp6_stream_source(uring::tcp6_stream_source{&ring}),
                            uring::legacy::tcp_stream_source(uring::tcp_stream_source{&ring})},
                           secret),
      servers_path_(files.servers), hosts_path_(files.hosts), looked_(loop.now()) {
  reload();
}

system_resolver::servers_text system_resolver::read_servers() const {
  system_file from(servers_path_, files_error::servers_unreadable);
  servers_text out{.was = from.was};
  while (!read_part(from, out.text, max_file)) {
  }
  return out;
}

void system_resolver::reload() {
  servers_text servers = read_servers();
  take_hosts(system_file(hosts_path_, files_error::hosts_unreadable));
  files_stats_.read += 2;
  servers_ = std::move(servers);
  looked_ = now();
  take_settings();
}

void system_resolver::look_again() {
  if (now() - looked_ < look_again_after)
    return;
  looked_ = now();
  if (system_file::look_at(servers_path_) != servers_.was)
    read_servers_again();
  if (!hosts_.has_newer() && system_file::look_at(hosts_path_) != hosts_.was())
    open_hosts_again();
}

// A file that is gone may be on its way back, from an editor that writes a new one: the old
// answers stay then too.
void system_resolver::read_servers_again() {
  try {
    servers_text fresh = read_servers();
    if (fresh.was != system_file::identity{}) {
      servers_ = std::move(fresh);
      ++files_stats_.read;
      take_settings();
      return;
    }
  } catch (const failure&) { // counted below: a lookup does not fail for it
  }
  ++files_stats_.failed;
}

// The same for the hosts file. searching_resolver reads it, and counts how that ends.
void system_resolver::open_hosts_again() {
  try {
    system_file from(hosts_path_, files_error::hosts_unreadable);
    if (from.was != system_file::identity{}) {
      begin_hosts(std::move(from));
      return;
    }
  } catch (const failure&) {
  }
  ++files_stats_.failed;
}

void system_resolver::take_settings() noexcept {
  // More than are asked, for a machine without IPv6: the ones that it can reach may come late.
  std::array<io::ipv6_address, 8> servers;
  std::size_t count = parse_resolv_conf(servers_.text, servers);
  if (count == 0 && !names_a_server(servers_.text))
    servers[count++] = io::ipv6_address::mapped(io::ipv4_address{0x7f000001});
  set_servers(std::span<const io::ipv6_address>(servers).first(count));
  std::array<std::string_view, search_list::most> suffixes;
  const std::size_t known = parse_search_line(servers_.text, suffixes);
  set_search(std::span<const std::string_view>(suffixes).first(known), parse_ndots(servers_.text));
}

vtr::task<system_result> system_resolver::look_up(host_text host, std::uint16_t type,
                                                  io::cancel_token stop) {
  return search_for(*this, host, type, stop);
}

} // namespace vtr::dns
