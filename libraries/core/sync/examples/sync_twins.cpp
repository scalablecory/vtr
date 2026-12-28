// Finds the photos that you have twice: sync_twins FOLDER.
#include <cstddef>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <map>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>
#include <vtr/core/output.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/exec/program.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/sync/workers.hpp>

using namespace vtr;
namespace files = std::filesystem;

// guide: twins
// Reads the whole file, which takes as long as the disk needs.
crypto::sha256::digest fingerprint(const files::path& file) {
  std::ifstream in(file, std::ios::binary);
  if (!in)
    throw std::runtime_error("cannot be read");
  crypto::sha256 all;
  std::vector<char> piece(1 << 16);
  while (in.read(piece.data(), std::ssize(piece)), in.gcount() > 0)
    all.update(std::as_bytes(std::span(piece).first(static_cast<std::size_t>(in.gcount()))));
  return all.finish();
}

struct search {
  sync::workers readers;
  std::map<crypto::sha256::digest, std::string> seen{};
};

task<void> look_at(search& here, files::path file) {
  const std::string name = file.filename().string();
  try {
    const auto print = co_await here.readers.run([&] { return fingerprint(file); });
    const auto [first, is_new] = here.seen.try_emplace(print, name); // on the loop: no lock
    if (!is_new)
      std::printf("%s is %s once more\n", name.c_str(), first->second.c_str());
  } catch (const std::exception& failure) {
    std::printf("%s: %s\n", name.c_str(), failure.what());
  }
}

task<void> look_through(exec::program& loop, files::path folder) {
  search here{sync::workers(loop, 4)}; // four files at a time
  co_await exec::with_scope([&](exec::open_scope& all) {
    for (const auto& entry : files::directory_iterator(folder))
      if (!entry.is_directory())
        all.start(look_at(here, entry.path()));
  });
  std::printf("%zu different files\n", here.seen.size());
}
// guide: end

int main(int argc, char** argv) {
  if (argc != 2) {
    std::puts("sync_twins FOLDER");
    return 2;
  }
  try {
    exec::run([&](exec::program& loop) { return look_through(loop, argv[1]); });
    return end_of_output(); // 1 when a full disk did not take all of it
  } catch (const files::filesystem_error& failure) {
    std::puts(failure.what());
    return 1;
  }
}
