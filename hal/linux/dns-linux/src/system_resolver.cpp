// system_resolver over stat(2), open(2) and read(2); contract in vtr/dns/system_resolver.hpp.
#include <vtr/dns/system_resolver.hpp>

#include <algorithm>
#include <array>
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/dns/hosts.hpp>
#include <vtr/dns/resolv_conf.hpp>

namespace vtr::dns {

namespace {

// Closes its descriptor. Opened without waiting, should a pipe be where the file was.
class open_file {
public:
  explicit open_file(const char* path) noexcept
      : fd_(::open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK)) {}
  open_file(const open_file&) = delete;
  open_file& operator=(const open_file&) = delete;
  ~open_file() {
    if (fd_ >= 0)
      ::close(fd_);
  }
  [[nodiscard]] int fd() const noexcept { return fd_; }

private:
  const int fd_;
};

std::int64_t nanoseconds(const ::timespec& at) noexcept {
  return std::int64_t{at.tv_sec} * 1'000'000'000 + at.tv_nsec;
}

// Counts a lookup while it is under way, whichever way it ends.
class counted {
public:
  explicit counted(unsigned& count) noexcept : count_(count) { ++count_; }
  counted(const counted&) = delete;
  counted& operator=(const counted&) = delete;
  ~counted() { --count_; }

private:
  unsigned& count_;
};

} // namespace

system_resolver::system_resolver(uring::ring& ring, exec::executor& loop, const random::key& secret,
                                 const system_files& files)
    : loop_(&loop), servers_file_{std::string(files.servers)},
      hosts_file_{std::string(files.hosts)}, looked_(loop.now()),
      sockets_(uring::udp6_socket_source{&ring}), streams_(uring::tcp6_stream_source{&ring}),
      resolver_(sockets_, streams_, loop, buffers_, {.seed = secret}) {
  (void)uring::udp6_socket_source{&ring}.open(); // throws where there is no IPv6
  reload();
}

system_resolver::~system_resolver() { VTR_ASSERT(lookups_ == 0); }

system_resolver::identity system_resolver::look_at(const std::string& path) noexcept {
  struct ::stat is{};
  if (::stat(path.c_str(), &is) != 0)
    return {};
  return {.device = is.st_dev,
          .number = is.st_ino,
          .size = static_cast<std::uint64_t>(is.st_size),
          .written_ns = nanoseconds(is.st_mtim),
          .changed_ns = nanoseconds(is.st_ctim)};
}

system_resolver::file system_resolver::read(const std::string& path, files_error unreadable) {
  // Before the text is read, so that a change in between is seen the next time.
  file out{.path = path, .was = look_at(path)};
  const open_file from(path.c_str());
  if (from.fd() < 0) {
    if (errno == ENOENT || errno == ENOTDIR)
      return {.path = path};
    raise<io_failure>(unreadable);
  }
  constexpr std::size_t part = 16 * 1024;
  while (true) {
    const std::size_t before = out.text.size();
    out.text.resize(before + part);
    const ::ssize_t got = ::read(from.fd(), out.text.data() + before, part);
    out.text.resize(before + (got > 0 ? static_cast<std::size_t>(got) : 0));
    if (got == 0)
      return out;
    if (got < 0 && errno != EINTR)
      raise<io_failure>(unreadable);
    if (out.text.size() > max_file)
      raise<out_of_space>(files_error::too_large);
  }
}

void system_resolver::reload() {
  file servers = read(servers_file_.path, files_error::servers_unreadable);
  file hosts = read(hosts_file_.path, files_error::hosts_unreadable);
  files_stats_.read += 2;
  servers_file_ = std::move(servers);
  hosts_file_ = std::move(hosts);
  looked_ = loop_->now();
  take_servers();
}

void system_resolver::look_at_files() {
  if (loop_->now() - looked_ < look_again_after)
    return;
  looked_ = loop_->now();
  if (look_at(servers_file_.path) != servers_file_.was) {
    read_again(servers_file_, files_error::servers_unreadable);
    take_servers();
  }
  if (look_at(hosts_file_.path) != hosts_file_.was)
    read_again(hosts_file_, files_error::hosts_unreadable);
}

// A file that is gone may be on its way back, from an editor that writes a new one: the old
// answers stay then too.
void system_resolver::read_again(file& known, files_error unreadable) {
  try {
    file fresh = read(known.path, unreadable);
    if (fresh.was != identity{}) {
      known = std::move(fresh);
      ++files_stats_.read;
      return;
    }
  } catch (const failure&) { // counted below: a lookup does not fail for it
  }
  ++files_stats_.failed;
}

void system_resolver::take_servers() noexcept {
  std::array<io::ipv6_address, resolver_type::max_servers> named;
  std::size_t count = parse_resolv_conf(servers_file_.text, named);
  if (count == 0 && !names_a_server(servers_file_.text))
    named[count++] = io::ipv6_address::mapped(io::ipv4_address{0x7f000001});
  std::array<io::ipv6_endpoint, resolver_type::max_servers> now{};
  for (std::size_t i = 0; i < count; ++i)
    now[i] = {named[i], server_port};
  if (std::ranges::equal(std::span(now).first(count), servers()))
    return; // what they said still holds
  servers_ = now;
  server_count_ = count;
  resolver_.set_servers(servers());
}

vtr::task<result> system_resolver::look_up(host_text host, std::uint16_t type,
                                           io::cancel_token stop) {
  const counted under_way(lookups_);
  if (host.c_str() && (type == type_a || type == type_aaaa)) {
    look_at_files();
    if (const auto known = known_here(host.c_str(), type == type_a ? family::ipv4 : family::ipv6,
                                      hosts_file_.text, loop_->now()))
      co_return *known;
  }
  co_return co_await resolver_.resolve(host.c_str(), type, stop);
}

} // namespace vtr::dns
