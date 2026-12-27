#include <vtr/desk/detail/trouble.hpp>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <span>
#include <sys/stat.h>
#include <unistd.h>

namespace vtr::desk::detail {

namespace {

class folder {
public:
  explicit folder(const char* path) noexcept : open_(::opendir(path)) {}
  folder(const folder&) = delete;
  folder& operator=(const folder&) = delete;
  ~folder() {
    if (open_ != nullptr)
      ::closedir(open_);
  }
  // The next name in it; null at the end, and at once for a folder that is not to be read.
  const char* next() noexcept {
    const ::dirent* const one = open_ != nullptr ? ::readdir(open_) : nullptr;
    return one != nullptr ? one->d_name : nullptr;
  }

private:
  DIR* open_;
};

// The first `into.size()` bytes of a small file; empty when it is not to be read.
std::string_view read_file(const char* path, std::span<char> into) noexcept {
  const int file = ::open(path, O_RDONLY | O_CLOEXEC);
  if (file < 0)
    return {};
  const ssize_t n = ::read(file, into.data(), into.size());
  ::close(file);
  return {into.data(), static_cast<std::size_t>(std::max<ssize_t>(n, 0))};
}

// Another network of this computer (a namespace) may have a device of the same name.
bool in_our_network(const char* process) noexcept {
  std::array<char, 320> path;
  struct ::stat ours{}, theirs{};
  std::snprintf(path.data(), path.size(), "/proc/%s/ns/net", process);
  return ::stat("/proc/self/ns/net", &ours) == 0 && ::stat(path.data(), &theirs) == 0 &&
         ours.st_ino == theirs.st_ino && ours.st_dev == theirs.st_dev;
}

bool has(const char* process, std::string_view device) noexcept {
  std::array<char, 640> path;
  std::snprintf(path.data(), path.size(), "/proc/%s/fdinfo", process);
  folder files(path.data());
  while (const char* const one = files.next()) {
    std::snprintf(path.data(), path.size(), "/proc/%s/fdinfo/%s", process, one);
    std::array<char, 512> text;
    const std::string_view info = read_file(path.data(), text);
    constexpr std::string_view key = "\niff:\t";
    const std::size_t at = info.find(key);
    if (at == info.npos)
      continue;
    const std::string_view rest = info.substr(at + key.size());
    if (rest.substr(0, rest.find('\n')) == device)
      return true;
  }
  return false;
}

[[gnu::format(printf, 1, 2)]] sentence write(const char* format, ...) noexcept {
  sentence out;
  std::va_list parts;
  va_start(parts, format);
  const int n = std::vsnprintf(out.text.data(), out.text.size(), format, parts);
  va_end(parts);
  out.length = std::min(static_cast<std::size_t>(std::max(n, 0)), out.text.size() - 1);
  return out;
}

sentence describe_taken(const char* device, asker who, const holder& by) noexcept {
  if (by.process == 0)
    return write("another program has %s. See which: %sfuser -v /dev/net/tun", device,
                 who.is_root ? "" : "sudo ");
  if (by.process == who.process)
    return write("this program has %s already: a second card needs a device of its own", device);
  if (by.stopped)
    return write("another program has %s: %s, which is stopped. End it: kill %d; kill -CONT %d",
                 device, by.program.data(), by.process, by.process);
  return write("another program has %s: %s. End it: kill %d", device, by.program.data(),
               by.process);
}

} // namespace

holder who_has(std::string_view device) noexcept {
  holder found;
  folder all("/proc");
  while (const char* const one = all.next()) {
    const char* const end = one + std::strlen(one);
    int process = 0;
    const auto read = std::from_chars(one, end, process);
    if (read.ec != std::errc{} || read.ptr != end || !in_our_network(one) || !has(one, device))
      continue;
    found.process = process;
    std::array<char, 320> path;
    std::snprintf(path.data(), path.size(), "/proc/%s/comm", one);
    const std::string_view name =
        read_file(path.data(), std::span(found.program).first(found.program.size() - 1));
    found.program[std::min(name.find('\n'), name.size())] = '\0';
    // "PID (NAME) STATE ...", and a name may hold a parenthesis itself.
    std::snprintf(path.data(), path.size(), "/proc/%s/stat", one);
    std::array<char, 64> text;
    const std::string_view stat = read_file(path.data(), text);
    const std::size_t named = stat.rfind(") ");
    found.stopped = named != stat.npos && stat.substr(named).starts_with(") T");
    break;
  }
  return found;
}

error trouble_of(int refusal) noexcept {
  switch (refusal) {
  case EPERM:
  case EACCES:
    return error::not_allowed;
  case EMFILE:
  case ENFILE:
  case ENOMEM:
    return error::no_room;
  default: // no file /dev/net/tun, or one without its driver
    return error::no_tap;
  }
}

error trouble_of_device(int refusal) noexcept {
  if (refusal == EBUSY)
    return error::taken;
  const error why = trouble_of(refusal);
  return why == error::no_tap ? error::not_a_tap : why; // EINVAL; E2BIG with several queues
}

sentence describe(error why, const char* device, asker who, const holder& by) noexcept {
  const char* const sudo = who.is_root ? "" : "sudo ";
  const char* const owner = who.is_root ? "" : " user $USER";
  switch (why) {
  case error::no_device:
    return write("there is no %s. Make it: %sip tuntap add dev %s mode tap%s; %sip link set %s up",
                 device, sudo, device, owner, sudo, device);
  case error::down:
    return write("%s is down. Turn it on: %sip link set %s up", device, sudo, device);
  case error::taken:
    return describe_taken(device, who, by);
  case error::not_allowed: { // whose user may be using it: so another one, and not this one made
                             // again
    const char* const other = std::strcmp(device, "desk0") == 0 ? "desk1" : "desk0";
    return write("%s is another user's. Take one of your own, %s: "
                 "sudo ip tuntap add dev %s mode tap user $USER; sudo ip link set %s up",
                 device, other, other, other);
  }
  case error::no_tap:
    return write("this Linux has no TAP devices. Load them: %smodprobe tun", sudo);
  case error::not_a_tap:
    return write("%s is no TAP device, or one with several queues: take another name", device);
  case error::no_room:
  case error::bad_name:
  case error::no_ring:
    break;
  }
  return write("%s cannot be opened: this process has no memory left, or no file descriptor",
               device);
}

sentence describe_closed_tun() noexcept {
  return write("you may not open /dev/net/tun. Allow it: sudo chmod 666 /dev/net/tun");
}

sentence describe_back(const char* device) noexcept { return write("%s is back", device); }

} // namespace vtr::desk::detail
