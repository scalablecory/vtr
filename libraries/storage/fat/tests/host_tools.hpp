// The host's dosfstools and mtools for the interop cases: finding a tool, running it, its
// output, and an image in a file. Mirrored in libraries/storage/exfat/tests/host_tools.hpp:
// change both.
#pragma once

#include <vtr/core/panic.hpp>

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <string>
#include <unistd.h>
#include <vector>

namespace vtr::fat::testing {

// A tool's path; ctest's PATH may not reach /usr/sbin. Empty: not installed.
inline std::string tool(const char* name) {
  for (const char* dir : {"/usr/sbin/", "/sbin/", "/usr/bin/", "/bin/"}) {
    std::string p = std::string(dir) + name;
    if (::access(p.c_str(), X_OK) == 0)
      return p;
  }
  return {};
}
inline int sh(const std::string& cmd) {
  const int s = std::system(("MTOOLS_SKIP_CHECK=1 " + cmd + " >/dev/null 2>&1").c_str());
  return WIFEXITED(s) ? WEXITSTATUS(s) : -1;
}
inline std::string capture(const std::string& cmd) {
  std::string out;
  FILE* p = ::popen(("MTOOLS_SKIP_CHECK=1 " + cmd).c_str(), "r");
  if (!p)
    return out;
  char buf[4096];
  std::size_t n;
  while ((n = std::fread(buf, 1, sizeof buf, p)) > 0)
    out.append(buf, n);
  ::pclose(p);
  return out;
}

// A file for an image, removed with the object.
struct temp_file {
  temp_file() {
    char name[] = "fat_test.XXXXXX";
    const int fd = ::mkstemp(name);
    VTR_ASSERT(fd >= 0);
    ::close(fd);
    path = name;
  }
  ~temp_file() { ::unlink(path.c_str()); }
  std::vector<std::byte> load() const {
    std::vector<std::byte> v;
    FILE* f = std::fopen(path.c_str(), "rb");
    std::byte b[65536];
    std::size_t n;
    while ((n = std::fread(b, 1, sizeof b, f)) > 0)
      v.insert(v.end(), b, b + n);
    std::fclose(f);
    return v;
  }
  void store(std::span<const std::byte> v) const {
    FILE* f = std::fopen(path.c_str(), "wb");
    std::fwrite(v.data(), 1, v.size(), f);
    std::fclose(f);
  }
  std::string path;
};

} // namespace vtr::fat::testing
