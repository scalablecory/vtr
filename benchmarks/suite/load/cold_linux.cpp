#include "cold.hpp"

#include <fcntl.h>
#include <stdexcept>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace load {

cold_file::cold_file(const std::string& name) {
  const int file = ::open(name.c_str(), O_RDWR | O_CLOEXEC);
  struct ::stat its{};
  void* at = MAP_FAILED;
  if (file >= 0 && ::fstat(file, &its) == 0 && its.st_size == sizeof(cold_line))
    at = ::mmap(nullptr, sizeof(cold_line), PROT_READ | PROT_WRITE, MAP_SHARED, file, 0);
  if (file >= 0)
    ::close(file); // the mapping stays
  if (at == MAP_FAILED)
    throw std::runtime_error("the file with the shop's next session, " + name +
                             ", cannot be used: start benchmarks/suite/database.py again");
  line_ = static_cast<cold_line*>(at);
}

cold_file::~cold_file() { ::munmap(line_, sizeof(cold_line)); }

} // namespace load
