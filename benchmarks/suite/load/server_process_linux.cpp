// Linux's /proc: which process has a listening socket, its threads, and where they may run.
#include "server_process.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <system_error>

#include <sched.h>
#include <unistd.h>

namespace load {
namespace {

namespace files = std::filesystem;

std::string text_of(const files::path& path) {
  std::ifstream in(path);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

template <class Number>
bool read_number(std::string_view text, Number& out, int base = 10) {
  const auto read = std::from_chars(text.data(), text.data() + text.size(), out, base);
  return !text.empty() && read.ec == std::errc{} && read.ptr == text.data() + text.size();
}

// The names in a directory of /proc that are numbers. One that goes away meanwhile has none.
std::vector<int> numbers_in(const files::path& directory) {
  std::vector<int> out;
  std::error_code gone;
  files::directory_iterator each(directory, files::directory_options::skip_permission_denied, gone);
  for (; !gone && each != files::directory_iterator(); each.increment(gone)) {
    int number = 0;
    if (read_number(each->path().filename().string(), number))
      out.push_back(number);
  }
  return out;
}

// "0100007F:1F90" or 32 digits before the colon: the address in words of the machine's order.
bool read_address(std::string_view text, vtr::io::ipv6_endpoint& out) {
  const std::size_t colon = text.find(':');
  if (colon != 8 && colon != 32)
    return false;
  std::array<std::uint8_t, 16> bytes{};
  for (std::size_t i = 0; i < colon / 8; ++i) {
    std::uint32_t word = 0;
    if (!read_number(text.substr(i * 8, 8), word, 16))
      return false;
    std::memcpy(bytes.data() + i * 4, &word, 4);
  }
  std::uint16_t port = 0;
  if (!read_number(text.substr(colon + 1), port, 16))
    return false;
  if (colon == 8)
    out = vtr::io::ipv6_endpoint(vtr::io::ipv4_endpoint(
        vtr::io::ipv4_address::from_octets(bytes[0], bytes[1], bytes[2], bytes[3]), port));
  else
    out = vtr::io::ipv6_endpoint(vtr::io::ipv6_address{bytes}, port);
  return true;
}

// A thread that the kernel runs for the process (io_uring's) is no one of its program's.
bool is_kernels(int process, int thread) {
  return text_of("/proc/" + std::to_string(process) + "/task/" + std::to_string(thread) + "/comm")
      .starts_with("iou-");
}

} // namespace

std::vector<std::uint64_t> listening_at(const vtr::io::ipv6_endpoint& at, std::string_view tcp,
                                        std::string_view tcp6) {
  constexpr std::string_view listens = "0A";
  // As the kernel chooses: the very address, then all of its family, then all of both.
  std::array<std::vector<std::uint64_t>, 3> found;
  const vtr::io::ipv6_address all_v4 = vtr::io::ipv6_address::mapped(vtr::io::ipv4_address::any());
  for (const std::string_view list : {tcp, tcp6}) {
    std::istringstream lines{std::string(list)};
    for (std::string line; std::getline(lines, line);) {
      std::istringstream words(line);
      const std::vector<std::string> word{std::istream_iterator<std::string>(words), {}};
      vtr::io::ipv6_endpoint bound;
      std::uint64_t socket = 0;
      if (word.size() < 10 || word[3] != listens || !read_address(word[1], bound) ||
          bound.port() != at.port() || !read_number(word[9], socket))
        continue;
      if (bound.address() == at.address())
        found[0].push_back(socket);
      else if (at.is_v4() && bound.address() == all_v4)
        found[1].push_back(socket);
      else if (bound.address().is_any())
        found[2].push_back(socket);
    }
  }
  for (auto& each : found)
    if (!each.empty())
      return each;
  return {};
}

std::expected<server_process, std::string>
server_process::behind(const vtr::io::ipv6_endpoint& at) {
  const auto sockets = listening_at(at, text_of("/proc/net/tcp"), text_of("/proc/net/tcp6"));
  const std::string port = std::to_string(at.port());
  if (sockets.empty())
    return std::unexpected("no program of this system listens on port " + port +
                           ", so nobody knows how much its server computes. It may run in a "
                           "container, a virtual machine or on Windows");
  std::vector<std::string> links;
  for (const std::uint64_t each : sockets)
    links.push_back("socket:[" + std::to_string(each) + "]");
  server_process out;
  for (const int process : numbers_in("/proc")) {
    const files::path open = "/proc/" + std::to_string(process) + "/fd";
    for (const int file : numbers_in(open)) {
      std::error_code gone;
      const std::string to = files::read_symlink(open / std::to_string(file), gone).string();
      if (!gone && std::find(links.begin(), links.end(), to) != links.end()) {
        out.processes_.push_back(process);
        break;
      }
    }
  }
  if (out.processes_.empty())
    return std::unexpected("the server on port " + port +
                           " belongs to another user, so this program cannot see how much it "
                           "computes. Start both as the same user");
  std::string called = text_of("/proc/" + std::to_string(out.processes_.front()) + "/comm");
  while (!called.empty() && called.back() == '\n')
    called.pop_back();
  out.name_ = called + (out.processes_.size() == 1
                            ? " (process " + std::to_string(out.processes_.front()) + ")"
                            : " (" + std::to_string(out.processes_.size()) + " processes)");
  return out;
}

std::optional<server_process::times> server_process::until_now() const {
  times all;
  for (const int each : processes_) {
    ::clockid_t clock{};
    ::timespec now{};
    if (::clock_getcpuclockid(each, &clock) != 0 || ::clock_gettime(clock, &now) != 0)
      return std::nullopt;
    all.computed =
        all.computed + vtr::time::seconds(now.tv_sec) + vtr::time::nanoseconds(now.tv_nsec);
    const std::string tasks = "/proc/" + std::to_string(each) + "/task/";
    for (const int thread : numbers_in(tasks)) {
      // "331613 666293237 85": ran, stood in line, how often. A kernel without them has no file.
      std::istringstream words(text_of(tasks + std::to_string(thread) + "/schedstat"));
      std::int64_t ran = 0;
      std::int64_t waited = 0;
      if (words >> ran >> waited)
        all.waited = all.waited + vtr::time::nanoseconds(waited);
    }
  }
  return all;
}

std::size_t server_process::processors() const {
  ::cpu_set_t all;
  CPU_ZERO(&all);
  std::size_t threads = 0;
  for (const int process : processes_)
    for (const int thread : numbers_in("/proc/" + std::to_string(process) + "/task")) {
      ::cpu_set_t its;
      CPU_ZERO(&its);
      if (is_kernels(process, thread) || ::sched_getaffinity(thread, sizeof its, &its) != 0)
        continue;
      ++threads;
      CPU_OR(&all, &all, &its);
    }
  return std::min(threads, static_cast<std::size_t>(CPU_COUNT(&all)));
}

} // namespace load
