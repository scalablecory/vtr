#include <vtr/topology/linux.hpp>

#include <cerrno>
#include <charconv>
#include <cstdio>
#include <dirent.h>
#include <fcntl.h>
#include <sched.h>
#include <unistd.h>

namespace vtr::topology::linux_sysfs {
namespace {

// A path built in a fixed buffer; too long a path is reported as missing.
class path {
public:
  explicit path(std::string_view root) noexcept { put(root); }
  path& put(std::string_view s) noexcept {
    for (char c : s) {
      if (n_ + 1 >= sizeof b_) {
        ok_ = false;
        return *this;
      }
      b_[n_++] = c;
    }
    b_[n_] = '\0';
    return *this;
  }
  path& put(unsigned v) noexcept {
    char d[12];
    const int k = std::snprintf(d, sizeof d, "%u", v);
    return put(std::string_view(d, k > 0 ? static_cast<std::size_t>(k) : 0));
  }
  [[nodiscard]] const char* c_str() const noexcept { return ok_ ? b_ : nullptr; }

private:
  char b_[512]{};
  std::size_t n_ = 0;
  bool ok_ = true;
};

// The file's content (at most 4095 bytes; a longer file is treated as malformed), or an
// empty view with `ok` false when it cannot be read.
struct file_text {
  char buf[4096];
  std::string_view text;
  bool ok = false;
};

void read_file(const path& p, file_text& out, discovery_stats& st) noexcept {
  out.ok = false;
  out.text = {};
  const char* name = p.c_str();
  const int fd = name ? ::open(name, O_RDONLY | O_CLOEXEC) : -1;
  if (fd < 0) {
    ++st.files_missing;
    return;
  }
  std::size_t n = 0;
  for (;;) {
    const ssize_t r = ::read(fd, out.buf + n, sizeof out.buf - n);
    if (r < 0 && errno == EINTR)
      continue;
    if (r <= 0)
      break;
    n += static_cast<std::size_t>(r);
    if (n == sizeof out.buf)
      break;
  }
  ::close(fd);
  if (n == sizeof out.buf) { // too long for any of these files
    ++st.files_malformed;
    return;
  }
  ++st.files_read;
  out.text = {out.buf, n};
  out.ok = true;
}

template <class T>
std::optional<T> read_parsed(const path& p, file_text& f, discovery_stats& st,
                             std::optional<T> (*parse)(std::string_view) noexcept) noexcept {
  read_file(p, f, st);
  if (!f.ok)
    return std::nullopt;
  auto v = parse(f.text);
  if (!v)
    ++st.files_malformed;
  return v;
}

std::optional<cpu_set> cpu_list(std::string_view s) noexcept { return parse_cpu_list(s); }

// The lowest CPU of CPU `id`'s core by the kernel's list of them, which names the core; or
// max_cpus where there is no list, or one without the CPU itself.
std::uint16_t first_of_core(std::string_view root, unsigned id, file_text& f,
                            discovery_stats& st) noexcept {
  for (const std::string_view name :
       {"/topology/core_cpus_list", "/topology/thread_siblings_list"}) {
    const path list = path(root).put("/cpu/cpu").put(id).put(name);
    if (!list.c_str() || ::access(list.c_str(), F_OK) != 0)
      continue; // an older kernel, or not Linux's own tree: not a missing file
    const auto cpus = read_parsed(list, f, st, cpu_list);
    if (cpus && cpus->contains(id))
      return static_cast<std::uint16_t>(cpus->first());
  }
  return max_cpus;
}

// A core id that no CPU of m.cpus[i]'s package has; `skip`: CPUs whose id does not count.
std::uint16_t unused_core(const machine& m, std::size_t i, const cpu_set& skip) noexcept {
  unsigned next = 0;
  for (std::size_t j = 0; j < m.cpu_count; ++j)
    if (j != i && m.cpus[j].package == m.cpus[i].package && !skip.contains(m.cpus[j].id))
      next = m.cpus[j].core + 1u > next ? m.cpus[j].core + 1u : next;
  return static_cast<std::uint16_t>(next > 0xffff ? 0xffff : next);
}

// Makes (package, core) name one core, as `machine` has it, where the kernel's lists say
// that two cores share the pair. `first`: first_of_core of each of m.cpus.
void separate_cores(machine& m, const std::array<std::uint16_t, max_cpus>& first,
                    discovery_stats& st) noexcept {
  for (std::size_t i = 0; i < m.cpu_count; ++i) {
    if (first[i] == max_cpus)
      continue;
    cpu& c = m.cpus[i];
    const std::uint16_t before = c.core;
    bool repeated = false;
    std::size_t sibling = i;
    for (std::size_t j = 0; j < i; ++j) {
      if (m.cpus[j].package != c.package || first[j] == max_cpus)
        continue;
      if (first[j] == first[i])
        sibling = j;
      else if (m.cpus[j].core == c.core)
        repeated = true;
    }
    if (sibling != i)
      c.core = m.cpus[sibling].core;
    else if (repeated)
      c.core = unused_core(m, i, {});
    st.cores_renumbered += c.core != before;
  }
}

} // namespace

discovery_stats discover(machine& m, unsigned fallback_cpus, std::string_view root) noexcept {
  discovery_stats st;
  file_text f;
  read_file(path(root).put("/cpu/online"), f, st);
  unsigned ignored = 0;
  const auto online = f.ok ? parse_cpu_list(f.text, &ignored) : std::nullopt;
  if (f.ok && !online)
    ++st.files_malformed;
  if (!online || online->empty()) {
    single_node(m, fallback_cpus);
    return st;
  }
  m = machine{};
  m.cpus_ignored = static_cast<std::uint16_t>(ignored > 0xffff ? 0xffff : ignored);

  cpu_set core_unknown;
  std::array<std::uint16_t, max_cpus> first; // first_of_core of each of m.cpus
  for (unsigned id = 0; id < max_cpus; ++id) {
    if (!online->contains(id))
      continue;
    cpu c{static_cast<std::uint16_t>(id), 0, 0, 0};
    const auto core =
        read_parsed(path(root).put("/cpu/cpu").put(id).put("/topology/core_id"), f, st, parse_uint);
    if (core && *core <= 0xffff)
      c.core = static_cast<std::uint16_t>(*core);
    else
      core_unknown.add(id);
    const auto pkg = read_parsed(
        path(root).put("/cpu/cpu").put(id).put("/topology/physical_package_id"), f, st, parse_uint);
    if (pkg && *pkg <= 0xffff)
      c.package = static_cast<std::uint16_t>(*pkg);
    first[m.cpu_count] = first_of_core(root, id, f, st);
    m.cpus[m.cpu_count++] = c;

    for (unsigned i = 0; i < max_cache_indexes; ++i) {
      path dir = path(root).put("/cpu/cpu").put(id).put("/cache/index").put(i);
      const char* d = dir.c_str();
      if (!d || ::access(d, F_OK) != 0)
        break;
      const auto level = read_parsed(path(d).put("/level"), f, st, parse_uint);
      const auto type = read_parsed(path(d).put("/type"), f, st, parse_cache_type);
      const auto shared = read_parsed(path(d).put("/shared_cpu_list"), f, st, cpu_list);
      if (!level || *level == 0 || *level > 255 || !type || !shared)
        continue; // not enough to describe the cache
      cache k;
      k.level = static_cast<std::uint8_t>(*level);
      k.type = *type;
      k.shared = *shared;
      k.shared.add(id); // a cache is shared at least by the CPU that lists it
      if (const auto size = read_parsed(path(d).put("/size"), f, st, parse_size))
        k.size = *size;
      if (const auto line = read_parsed(path(d).put("/coherency_line_size"), f, st, parse_uint);
          line && *line <= 0xffff)
        k.line = static_cast<std::uint16_t>(*line);
      m.add_cache(k);
    }
  }

  // A CPU whose core is unknown gets a core id no CPU of its package uses (ids from
  // sysfs may be sparse), so smt_siblings never pairs it with another CPU by chance.
  st.cores_unknown = core_unknown.count();
  for (std::size_t i = 0; i < m.cpu_count; ++i) {
    if (!core_unknown.contains(m.cpus[i].id))
      continue;
    cpu_set pending; // those that still have no id
    for (std::size_t j = i; j < m.cpu_count; ++j)
      if (core_unknown.contains(m.cpus[j].id))
        pending.add(m.cpus[j].id);
    m.cpus[i].core = unused_core(m, i, pending);
  }
  separate_cores(m, first, st);

  // NUMA nodes: every node<N> directory (without node/, one node: every cpu.node is 0).
  unsigned highest = 0;
  bool any = false;
  path dir = path(root).put("/node");
  DIR* d = dir.c_str() ? ::opendir(dir.c_str()) : nullptr;
  while (d) {
    const dirent* e = ::readdir(d);
    if (!e)
      break;
    const std::string_view name(e->d_name);
    if (!name.starts_with("node") || name.size() == 4)
      continue;
    const std::string_view num = name.substr(4);
    if (num.find_first_not_of("0123456789") != std::string_view::npos)
      continue; // not a node directory
    const auto n = parse_uint(num);
    if (!n || *n >= 0xffff) { // too large for cpu::node (or for 32 bits)
      ++st.nodes_ignored;
      continue;
    }
    const auto cpus =
        read_parsed(path(dir.c_str()).put("/").put(name).put("/cpulist"), f, st, cpu_list);
    if (!cpus)
      continue;
    any = true;
    highest = static_cast<unsigned>(*n) > highest ? static_cast<unsigned>(*n) : highest;
    for (std::size_t i = 0; i < m.cpu_count; ++i)
      if (cpus->contains(m.cpus[i].id))
        m.cpus[i].node = static_cast<std::uint16_t>(*n);
  }
  if (d)
    ::closedir(d);
  m.node_count = static_cast<std::uint16_t>(any ? highest + 1 : 1);
  return st;
}

discovery_stats discover(machine& m) noexcept {
  const long n = ::sysconf(_SC_NPROCESSORS_ONLN);
  const auto st = discover(m, n > 0 ? static_cast<unsigned>(n) : 1u, default_root);
  m.allowed = this_process_affinity();
  return st;
}

cpu_set this_process_affinity() noexcept {
  cpu_set allowed;
  cpu_set_t set;
  CPU_ZERO(&set);
  if (::sched_getaffinity(0, sizeof set, &set) != 0)
    return allowed; // unknown: empty, every CPU
  for (unsigned id = 0; id < max_cpus && id < CPU_SETSIZE; ++id)
    if (CPU_ISSET(id, &set))
      allowed.add(id);
  return allowed;
}

namespace {
// A whole number, with blanks around it allowed; signed, for the -1 of "no limit".
std::optional<std::int64_t> whole(std::string_view s) noexcept {
  while (!s.empty() && (s.back() == '\n' || s.back() == ' '))
    s.remove_suffix(1);
  std::int64_t v = 0;
  const auto [end, failed] = std::from_chars(s.data(), s.data() + s.size(), v);
  if (failed != std::errc() || end != s.data() + s.size())
    return std::nullopt;
  return v;
}

// The limit of one group, in processors; nothing if it has none. `dir` is its directory.
std::optional<double> limit_of(const path& dir, bool version2, file_text& f) noexcept {
  const char* at = dir.c_str();
  if (!at)
    return std::nullopt;
  discovery_stats unused;
  std::optional<std::int64_t> quota, period;
  if (version2) { // "150000 100000", or "max 100000"
    read_file(path(at).put("/cpu.max"), f, unused);
    const auto blank = f.text.find(' ');
    if (!f.ok || blank == std::string_view::npos)
      return std::nullopt;
    quota = whole(f.text.substr(0, blank));
    period = whole(f.text.substr(blank + 1));
  } else {
    read_file(path(at).put("/cpu.cfs_quota_us"), f, unused);
    if (f.ok)
      quota = whole(f.text); // -1: no limit
    read_file(path(at).put("/cpu.cfs_period_us"), f, unused);
    if (f.ok)
      period = whole(f.text);
  }
  if (!quota || !period || *quota <= 0 || *period <= 0)
    return std::nullopt;
  return static_cast<double>(*quota) / static_cast<double>(*period);
}

// Whether the comma-separated `list` has `cpu`: "cpu,cpuacct" does, "cpuset" does not.
bool names_cpu(std::string_view list) noexcept {
  for (;;) {
    const auto comma = list.find(',');
    if (list.substr(0, comma) == "cpu")
      return true;
    if (comma == std::string_view::npos)
      return false;
    list.remove_prefix(comma + 1);
  }
}

// A group outside of what this process sees is told as "/../name": it cannot be looked up.
bool goes_up(std::string_view group) noexcept {
  return group.find("/../") != std::string_view::npos || group.ends_with("/..");
}
} // namespace

std::optional<double> cpu_time(std::string_view own, std::string_view root) noexcept {
  file_text groups, f;
  discovery_stats unused;
  read_file(path(own), groups, unused);
  std::optional<double> least;
  for (std::string_view rest = groups.text; !rest.empty();) { // "0::/a/b", "4:cpu,cpuacct:/a"
    const std::string_view line = rest.substr(0, rest.find('\n'));
    rest.remove_prefix(line.size() < rest.size() ? line.size() + 1 : line.size());
    const auto first = line.find(':');
    const auto second = first == std::string_view::npos ? first : line.find(':', first + 1);
    if (second == std::string_view::npos)
      continue;
    const std::string_view controllers = line.substr(first + 1, second - first - 1);
    std::string_view group = line.substr(second + 1);
    const bool version2 = controllers.empty();
    if (!version2 && !names_cpu(controllers))
      continue;
    if (goes_up(group))
      group = {};
    for (;;) { // the group, the one around it, and so on to the root
      while (group.ends_with('/'))
        group.remove_suffix(1);
      const auto limit = limit_of(path(root).put(version2 ? "" : "/cpu").put(group), version2, f);
      if (limit && (!least || *limit < *least))
        least = limit;
      if (group.empty())
        break;
      const auto slash = group.rfind('/');
      group = group.substr(0, slash == std::string_view::npos ? 0 : slash);
    }
  }
  return least;
}

std::optional<unsigned> node_of_interface(std::string_view name, std::string_view root) noexcept {
  if (name.empty() || name.starts_with('.') || name.find('/') != std::string_view::npos)
    return std::nullopt; // no interface's name: it would lead elsewhere
  // The device can lie on a bus of its own (virtio, USB) below the one whose place the kernel
  // knows: `device` is a link, and ".." from there is what the device is plugged into.
  path at = path(root).put("/").put(name).put("/device");
  for (int up = 0; up < 8; ++up) {
    const char* dir = at.c_str();
    if (!dir || ::access(dir, F_OK) != 0)
      return std::nullopt;
    const path file = path(dir).put("/numa_node");
    if (file.c_str() && ::access(file.c_str(), F_OK) == 0) {
      file_text f;
      discovery_stats unused;
      read_file(file, f, unused);
      const auto node = f.ok ? whole(f.text) : std::nullopt;
      if (!node || *node < 0 || *node >= 0xffff) // -1: the kernel does not know
        return std::nullopt;
      return static_cast<unsigned>(*node);
    }
    at.put("/..");
  }
  return std::nullopt;
}

bool pin_this_thread(unsigned cpu) noexcept {
  if (cpu >= CPU_SETSIZE)
    return false;
  cpu_set_t set;
  CPU_ZERO(&set);
  CPU_SET(cpu, &set);
  return ::sched_setaffinity(0, sizeof set, &set) == 0;
}

} // namespace vtr::topology::linux_sysfs
