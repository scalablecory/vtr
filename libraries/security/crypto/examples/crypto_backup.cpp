// A backup for somebody else's disk: `lock letter.txt` writes letter.txt.locked, and `open
// letter.txt` makes letter.txt of it again. The first run makes the key, in backup.key.
#include <array>
#include <cstddef>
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

namespace crypto = vtr::crypto;
using vtr::random::system_source;

std::vector<std::byte> load(const std::string& name) {
  std::ifstream file(name, std::ios::binary);
  if (!file || !std::filesystem::is_regular_file(name)) // a folder opens too, and has no bytes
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

// A new file, which only its user may read. (Windows has other rights: use a folder there.)
void save(const std::string& name, std::span<const std::byte> bytes) {
  using std::filesystem::perms;
  std::ofstream file(name, std::ios::binary | std::ios::noreplace);
  if (!file)
    throw std::runtime_error("cannot make " + name + ": is it there already?");
  std::filesystem::permissions(name, perms::owner_read | perms::owner_write);
  file.write(reinterpret_cast<const char*>(bytes.data()), std::ssize(bytes));
  file.close();
  if (!file) { // half a file would pass for a whole one, and be in the way of the next try
    std::filesystem::remove(name);
    throw std::runtime_error("cannot write " + name + ": is the disk full?");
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
  system_source chance;
  if (what == "lock") {
    const crypto::box mine(my_key(chance), chance);
    save(locked, mine.lock(file, load(file)));
    std::println("{} is ready", locked);
  } else {
    const crypto::box mine(crypto::box::key::from_bytes(load("backup.key")), chance);
    const auto content = mine.open(file, load(locked));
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
