#include "computer.hpp"
#include "system.hpp"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <string>

#include <sys/utsname.h>
#include <unistd.h>

namespace load {

computer about_this_computer() {
  computer out;
  std::ifstream lines("/proc/cpuinfo");
  for (std::string line; out.processor.empty() && std::getline(lines, line);)
    if (line.starts_with("model name"))
      if (const std::size_t at = line.find(": "); at != std::string::npos)
        out.processor = line.substr(at + 2);
  out.processors = static_cast<std::size_t>(std::max(1L, ::sysconf(_SC_NPROCESSORS_ONLN)));
  if (::utsname its{}; ::uname(&its) == 0)
    out.system = std::string(its.sysname) + " " + its.release;
  double load = 0;
  if (::getloadavg(&load, 1) == 1)
    out.load_before = load;
  out.for_the_tool = processors();
  return out;
}

} // namespace load
