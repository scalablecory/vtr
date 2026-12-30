// Linux's /proc: which process has a listening socket, its threads, and where they may run.
#include "server_process.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <system_error>
#include <utility>

#include <sched.h>
#include <unistd.h>

namespace load {
namespace {

namespace files = std::filesystem;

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

// What /proc/N/stat says of a process: its parent, and what its ended children had computed.
struct process_line {
  int parent = 0;
  vtr::time::duration children{};
  std::int64_t start_ms = 0; // after the computer's
  bool ended = false;        // and its parent has not taken note yet
};
std::optional<process_line> line_of(int process) {
  const std::string text = text_of("/proc/" + std::to_string(process) + "/stat");
  const std::size_t name_ends = text.rfind(')'); // the name may have anything in it
  if (name_ends == std::string::npos)
    return std::nullopt;
  std::istringstream words(text.substr(name_ends + 1));
  const std::vector<std::string> word{std::istream_iterator<std::string>(words), {}};
  process_line out;
  std::int64_t own = 0;
  std::int64_t systems = 0;
  std::int64_t start = 0;
  if (word.size() < 20 || !read_number(word[1], out.parent) || !read_number(word[13], own) ||
      !read_number(word[14], systems) || !read_number(word[19], start))
    return std::nullopt;
  static const std::int64_t tick_ns = 1'000'000'000 / ::sysconf(_SC_CLK_TCK);
  out.children = vtr::time::nanoseconds((own + systems) * tick_ns);
  out.start_ms = start * (tick_ns / 1'000'000);
  out.ended = word[0] == "Z" || word[0] == "X";
  return out;
}

// The processors on which a thread may run; nothing when it has ended.
std::optional<processor_set> allowed(int thread) {
  ::cpu_set_t its;
  CPU_ZERO(&its);
  if (::sched_getaffinity(thread, sizeof its, &its) != 0)
    return std::nullopt;
  processor_set out;
  static_assert(CPU_SETSIZE <= processor_set().size());
  for (std::size_t i = 0; i < CPU_SETSIZE; ++i)
    out[i] = CPU_ISSET(i, &its);
  return out;
}

// These processes with their children and those of the children. What starts this program may be
// the server itself, so it is none of a server's children: it counts when it is asked for, alone.
std::map<int, process_line> family_of(const std::vector<int>& processes) {
  std::map<int, process_line> all;
  for (const int each : numbers_in("/proc"))
    if (const auto line = line_of(each))
      all.emplace(each, *line);
  std::map<int, process_line> out;
  std::vector<int> next = processes;
  while (!next.empty()) {
    const int one = next.back();
    next.pop_back();
    const auto line = all.find(one);
    const bool own = one == ::getpid();
    if (line == all.end() || (own && !std::ranges::contains(processes, one)) ||
        !out.insert(*line).second || own)
      continue;
    for (const auto& [number, its] : all)
      if (its.parent == one)
        next.push_back(number);
  }
  return out;
}

// Whether all of these still run. A child that has ended is another matter: what it computed is
// still to be read.
bool all_run(const std::vector<int>& processes, const std::map<int, process_line>& family) {
  return std::ranges::all_of(processes, [&](int each) {
    const auto line = family.find(each);
    return line != family.end() && !line->second.ended;
  });
}

} // namespace

bool lines_are_told() noexcept { return true; }

std::string text_of(const std::string& path) {
  std::ifstream in(path);
  std::string out;
  std::array<char, 4096> part;
  // read() notes a failure in the stream, where an iterator over its buffer would throw it.
  while (in.read(part.data(), part.size()) || in.gcount() > 0)
    out.append(part.data(), static_cast<std::size_t>(in.gcount()));
  return in.bad() ? std::string() : out;
}

std::vector<std::uint64_t> listening_at(const vtr::io::ipv6_endpoint& at, std::string_view list4,
                                        std::string_view list6, port_kind kind) {
  // TCP_LISTEN; and of UDP, which has no such state, a socket without a peer (TCP_CLOSE).
  const std::string_view listens = kind == port_kind::tcp ? "0A" : "07";
  // As the kernel chooses: the very address, then all of its family, then all of both.
  std::array<std::vector<std::uint64_t>, 3> found;
  const vtr::io::ipv6_address all_v4 = vtr::io::ipv6_address::mapped(vtr::io::ipv4_address::any());
  for (const std::string_view list : {list4, list6}) {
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

datagram_losses losses_in(std::uint16_t port, std::string_view list, std::string_view list6) {
  datagram_losses out;
  for (const std::string_view each : {list, list6}) {
    std::istringstream lines{std::string(each)};
    for (std::string line; std::getline(lines, line);) {
      std::istringstream words(line);
      const std::vector<std::string> word{std::istream_iterator<std::string>(words), {}};
      vtr::io::ipv6_endpoint bound;
      std::uint64_t socket = 0;
      std::uint64_t lost = 0;
      if (word.size() >= 13 && read_address(word[1], bound) && bound.port() == port &&
          read_number(word[9], socket) && read_number(word[12], lost))
        out[socket] = lost;
    }
  }
  return out;
}

datagram_losses losses_until_now(std::uint16_t port) {
  return losses_in(port, text_of("/proc/net/udp"), text_of("/proc/net/udp6"));
}

std::expected<server_process, std::string> server_process::behind(const vtr::io::ipv6_endpoint& at,
                                                                  port_kind kind) {
  const std::string lists = kind == port_kind::tcp ? "/proc/net/tcp" : "/proc/net/udp";
  const auto sockets = listening_at(at, text_of(lists), text_of(lists + "6"), kind);
  const std::string port = std::to_string(at.port());
  if (sockets.empty())
    return std::unexpected("no program of this system listens on port " + port +
                           ", so nobody knows how much its server computes. It may run in a "
                           "container, a virtual machine or on Windows");
  std::vector<std::string> links;
  for (const std::uint64_t each : sockets)
    links.push_back("socket:[" + std::to_string(each) + "]");
  server_process out;
  std::vector<bool> seen(links.size());
  for (const int process : numbers_in("/proc")) {
    const files::path open = "/proc/" + std::to_string(process) + "/fd";
    bool listens = false;
    for (const int file : numbers_in(open)) {
      std::error_code gone;
      const std::string to = files::read_symlink(open / std::to_string(file), gone).string();
      const auto link = gone ? links.end() : std::find(links.begin(), links.end(), to);
      if (link == links.end())
        continue;
      seen[static_cast<std::size_t>(link - links.begin())] = true;
      listens = true;
    }
    if (listens)
      out.processes_.push_back(process);
  }
  if (out.processes_.empty())
    return std::unexpected("the server on port " + port +
                           " belongs to another user, so this program cannot see how much it "
                           "computes. Start both as the same user");
  out.hidden_ = static_cast<std::size_t>(std::count(seen.begin(), seen.end(), false));
  out.call_it_by_its_processes();
  return out;
}

std::optional<server_process> server_process::at_all(std::span<const std::uint16_t> ports) {
  std::optional<server_process> all;
  for (const std::uint16_t port : ports) {
    const auto one = behind(vtr::io::ipv6_endpoint(
        vtr::io::ipv4_endpoint(vtr::io::ipv4_address::from_octets(127, 0, 0, 1), port)));
    if (!one)
      return std::nullopt;
    if (all)
      all->join(*one);
    else
      all = *one;
  }
  return all;
}

std::expected<server_process, std::string> server_process::named(std::vector<int> numbers) {
  for (const int each : numbers)
    if (!line_of(each))
      return std::unexpected("there is no process " + std::to_string(each));
  server_process out;
  out.processes_ = std::move(numbers);
  out.call_it_by_its_processes();
  return out;
}

server_process server_process::this_one() {
  server_process out;
  out.processes_.push_back(::getpid());
  out.call_it_by_its_processes();
  return out;
}

processor_set server_process::given() const {
  processor_set out;
  for (const int each : processes_)
    out |= allowed(each).value_or(processor_set());
  return out;
}

std::vector<std::string> server_process::arguments() const {
  std::istringstream words(text_of("/proc/" + std::to_string(processes_.front()) + "/cmdline"));
  std::vector<std::string> out;
  for (std::string each; std::getline(words, each, '\0');)
    out.push_back(each);
  const char* const home = std::getenv("HOME");
  return arguments_to_keep(out, home != nullptr ? home : "");
}

std::string server_process::start() const {
  const auto line = line_of(processes_.front());
  if (!line)
    return "";
  std::array<char, 80> text{};
  std::snprintf(text.data(), text.size(), "%d, %.2f s after the computer's", processes_.front(),
                static_cast<double>(line->start_ms) / 1000);
  return text.data();
}

void server_process::call_it_by_its_processes() {
  std::string called = text_of("/proc/" + std::to_string(processes_.front()) + "/comm");
  while (!called.empty() && called.back() == '\n')
    called.pop_back();
  const std::size_t all = std::max(family_of(processes_).size(), processes_.size());
  name_ = called + (all == 1 ? " (process " + std::to_string(processes_.front()) + ")"
                             : " (" + std::to_string(all) + " processes)");
}

bool server_process::look_up() const { return false; }

std::vector<int> server_process::numbers() const {
  std::vector<int> out;
  for (const auto& [number, line] : family_of(processes_))
    out.push_back(number);
  return out;
}

std::optional<server_times> server_process::until_now() const {
  const auto family = family_of(processes_);
  if (!all_run(processes_, family))
    return std::nullopt;
  server_times all;
  for (const auto& [number, line] : family) {
    ::clockid_t clock{};
    ::timespec now{};
    if (::clock_getcpuclockid(number, &clock) == 0 && ::clock_gettime(clock, &now) == 0)
      all.processes[number] = {vtr::time::seconds(now.tv_sec) + vtr::time::nanoseconds(now.tv_nsec),
                               line.children};
  }
  all.at_ns = std::chrono::steady_clock::now().time_since_epoch() / std::chrono::nanoseconds(1);
  for (const auto& [number, line] : family) {
    const std::string tasks = "/proc/" + std::to_string(number) + "/task/";
    for (const int thread : numbers_in(tasks)) {
      // "331613 666293237 85": ran, stood in line, how often. A kernel without them has no file.
      std::istringstream words(text_of(tasks + std::to_string(thread) + "/schedstat"));
      std::int64_t ran = 0;
      std::int64_t waited = 0;
      if (words >> ran >> waited && !is_kernels(number, thread))
        all.threads[thread] = {vtr::time::nanoseconds(ran), vtr::time::nanoseconds(waited)};
    }
  }
  return all;
}

std::optional<holding> server_process::holds() const {
  const auto family = family_of(processes_);
  if (!all_run(processes_, family))
    return std::nullopt;
  holding out;
  std::uint64_t most_shared = 0;
  for (const auto& [number, line] : family) {
    const std::string its = "/proc/" + std::to_string(number);
    std::uint64_t shared = 0;
    std::istringstream lines(text_of(its + "/status"));
    for (std::string each; std::getline(lines, each);) {
      std::istringstream words(each); // "RssAnon:     1234 kB"
      std::string name;
      std::uint64_t kilobytes = 0;
      if (!(words >> name >> kilobytes))
        continue;
      if (name == "RssAnon:" || name == "VmSwap:")
        out.memory += kilobytes * 1024;
      else if (name == "RssShmem:")
        shared = kilobytes * 1024;
    }
    most_shared = std::max(most_shared, shared);
    out.files += numbers_in(its + "/fd").size();
  }
  out.memory += most_shared;
  return out;
}

void server_process::join(const server_process& other) {
  processes_.insert(processes_.end(), other.processes_.begin(), other.processes_.end());
}

allowance server_process::processors() const {
  std::vector<processor_set> first;
  std::vector<processor_set> others;
  for (const auto& [number, line] : family_of(processes_))
    for (const int thread : numbers_in("/proc/" + std::to_string(number) + "/task")) {
      if (is_kernels(number, thread))
        continue;
      if (const auto its = allowed(thread)) // the first one has the process's number
        (thread == number ? first : others).push_back(*its);
    }
  return allowance_of(first, others);
}

} // namespace load
