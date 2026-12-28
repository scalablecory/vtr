// A backup for somebody else's disk: `lock letter.txt` writes letter.txt.locked, and `open
// letter.txt` makes letter.txt of it again. The first run makes the key, in backup.key.
#include <array>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <print>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/crypto/box.hpp>
#include <vtr/random/system.hpp>
#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#endif

namespace crypto = vtr::crypto;
using vtr::random::system_source;

std::vector<std::byte> load(const std::string& name) {
  if (!std::filesystem::is_regular_file(name)) // a folder opens too, and has no bytes
    throw std::runtime_error("cannot read " + name);
  std::ifstream file(name, std::ios::binary);
  if (!file)
    throw std::runtime_error("cannot read " + name);
  std::vector<std::byte> bytes;
  std::array<char, 65536> piece;
  while (file.read(piece.data(), piece.size()), file.gcount() > 0) { // the last one is shorter
    const auto got = std::as_bytes(std::span(piece).first(static_cast<std::size_t>(file.gcount())));
    bytes.insert(bytes.end(), got.begin(), got.end());
  }
  if (!file.eof() || file.bad())
    throw std::runtime_error("cannot read " + name);
  return bytes;
}

// A file that was not there. On Linux it is its user's alone from the moment that it is there: with
// rights that are taken away later, somebody could open it in between. On Windows it has the
// rights of its folder.
std::FILE* make(const std::string& name) {
#ifdef _WIN32
  return std::fopen(name.c_str(), "wbx");
#else
  const int made = ::open(name.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
  return made < 0 ? nullptr : ::fdopen(made, "wb");
#endif
}

// A stick from a shop may know no rights, and then everybody has them all.
bool others_can_read([[maybe_unused]] std::FILE* file) {
#ifdef _WIN32
  return false; // not looked at: see the folder
#else
  struct ::stat about{};
  return ::fstat(::fileno(file), &about) != 0 || (about.st_mode & 0077) != 0;
#endif
}

void save(const std::string& name, std::span<const std::byte> bytes) {
  std::FILE* const file = make(name);
  if (file == nullptr)
    throw std::runtime_error("cannot make " + name + ": is it there already?");
  const bool open_to_all = others_can_read(file);
  const bool written =
      !open_to_all && std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
  if (std::fclose(file) != 0 || !written) { // half a file would pass for a whole one
    std::filesystem::remove(name);
    throw std::runtime_error("cannot write " + name +
                             (open_to_all ? ": others could read it here" : ": is the disk full?"));
  }
}

// guide: key
// Made once, and read back in each run after that. A copy of the file belongs in a safe.
crypto::box::key my_key(system_source& chance) {
  if (std::filesystem::exists("backup.key"))
    return crypto::box::key::from_bytes(load("backup.key"));
  const auto key = crypto::box::key::generate(chance);
  save("backup.key", key.view());
  return key;
}
// guide: end

// guide: box
int main(int argc, char** argv) try {
  const std::string_view what = argc == 3 ? argv[1] : "";
  if (what != "lock" && what != "open") {
    std::println(stderr, "usage: {} lock|open FILE", argv[0]);
    return 2;
  }
  const std::string file = argv[2], locked = file + ".locked";
  // The box knows its file by name, not by folder: both may move.
  const std::string name = std::filesystem::path(file).filename().string();
  if (what == "lock" && name == "backup.key") {
    std::println("the key cannot open the box that it lies in: put a copy of it in a safe");
    return 1;
  }
  system_source chance;
  if (what == "lock") {
    const crypto::box mine(my_key(chance), chance);
    save(locked, mine.lock({.name = name, .content = load(file)}));
    std::println("{} is ready", locked);
  } else {
    const crypto::box mine(crypto::box::key::from_bytes(load("backup.key")), chance);
    const auto content = mine.open(name, load(locked));
    if (!content) {
      std::println("{} was changed, or is another file, or was locked with another key", locked);
      return 1;
    }
    save(file, *content);
    std::println("{} is back", file);
  }
} catch (const std::exception& e) { // a file, or a key that is none, or no random bytes
  std::println("{}", e.what());
  return 1;
}
// guide: end
