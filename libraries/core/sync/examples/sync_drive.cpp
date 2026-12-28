// The first line of a file, if its drive answers within two seconds: sync_drive FILE.
#include <cstdio>
#include <exception>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vtr/core/output.hpp>
#include <vtr/exec/program.hpp>
#include <vtr/io/within.hpp>
#include <vtr/sync/workers.hpp>

using namespace vtr;

// guide: drive
std::string first_line(std::string file) {
  std::ifstream in(file); // a network drive that is gone can take minutes here
  std::string line;
  if (!std::getline(in, line))
    throw std::runtime_error("there is nothing to read");
  return line;
}

task<void> show(exec::program& here, std::string file) {
  sync::workers reader(here);
  const auto line = co_await io::within(
      here.loop(), 2_s, [&](auto stop) { return reader.run_with_copies(stop, first_line, file); });
  std::puts(line ? line->c_str() : "the drive does not answer");
} // waits here for a read that is still under way
// guide: end

int main(int argc, char** argv) {
  if (argc != 2) {
    std::puts("sync_drive FILE");
    return 2;
  }
  try {
    exec::run([&](exec::program& here) { return show(here, argv[1]); });
    return end_of_output(); // 1 when a full disk did not take all of it
  } catch (const std::exception& failure) {
    std::puts(failure.what());
    return 1;
  }
}
