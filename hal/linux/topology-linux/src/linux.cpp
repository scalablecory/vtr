#include <vtr/topology/linux.hpp>

#include <cerrno>
#include <cstdio>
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

  for (unsigned id = 0; id < max_cpus; ++id) {
    if (!online->contains(id))
      continue;
    cpu c{static_cast<std::uint16_t>(id), static_cast<std::uint16_t>(id), 0, 0};
    const auto core =
        read_parsed(path(root).put("/cpu/cpu").put(id).put("/topology/core_id"), f, st, parse_uint);
    if (core && *core <= 0xffff)
      c.core = static_cast<std::uint16_t>(*core);
    const auto pkg = read_parsed(
        path(root).put("/cpu/cpu").put(id).put("/topology/physical_package_id"), f, st, parse_uint);
    if (pkg && *pkg <= 0xffff)
      c.package = static_cast<std::uint16_t>(*pkg);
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

  // NUMA nodes: without node/, one node (every cpu.node is 0 already).
  unsigned highest = 0;
  bool any = false;
  for (unsigned n = 0; n < max_nodes; ++n) {
    path p = path(root).put("/node/node").put(n).put("/cpulist");
    const char* name = p.c_str();
    if (!name || ::access(name, F_OK) != 0)
      continue;
    const auto cpus = read_parsed(p, f, st, cpu_list);
    if (!cpus)
      continue;
    any = true;
    highest = n;
    for (std::size_t i = 0; i < m.cpu_count; ++i)
      if (cpus->contains(m.cpus[i].id))
        m.cpus[i].node = static_cast<std::uint16_t>(n);
  }
  m.node_count = static_cast<std::uint16_t>(any ? highest + 1 : 1);
  return st;
}

discovery_stats discover(machine& m) noexcept {
  const long n = ::sysconf(_SC_NPROCESSORS_ONLN);
  return discover(m, n > 0 ? static_cast<unsigned>(n) : 1u, default_root);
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
