// A backup for somebody else's disk: `lock letter.txt` writes letter.txt.locked, and `open
// letter.txt` makes letter.txt of it again. The first run makes the key, and says where it is.
#include <cstdint>
#include <exception>
#include <filesystem>
#include <print>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vtr/crypto/box.hpp>
#include <vtr/random/system.hpp>
#include <vtr/secrets/system.hpp>

namespace crypto = vtr::crypto;
namespace secrets = vtr::secrets;
using vtr::random::system_source;

// guide: key
// The same key in each run, from whatever folder it is started. Nobody else can read its file.
crypto::box::key my_key(const std::string& file, system_source& chance) {
  return secrets::read_or_make_key<crypto::box::key>(file, chance, [&] {
    std::println("I made a new key. Put a copy of it into a safe: {}", file);
  });
}
// guide: end

// guide: box
// All of a file, whoever else can read it: it is no secret of this program's.
secrets::bytes load(const std::string& name) {
  auto there = secrets::read(name, SIZE_MAX);
  if (!there)
    throw std::runtime_error("there is no such file");
  return std::move(there->content);
}

int main(int argc, char** argv) {
  const std::string_view what = argc == 3 ? argv[1] : "";
  if (what != "lock" && what != "open") {
    std::println(stderr, "usage: {} lock|open FILE", argv[0]);
    return 2;
  }
  const std::string file = argv[2], locked = file + ".locked";
  // The box knows its file by name, not by folder: both may move.
  const std::string name = std::filesystem::path(file).filename().string();
  if (what == "lock" && name == "backup.key") {
    std::println("the key cannot open the box that it lies in: put a copy of it into a safe");
    return 1;
  }
  std::string at = "backup.key"; // the file that a failure is about
  try {
    const std::string kept = secrets::path_for("crypto_backup", "backup.key");
    system_source chance;
    if (what == "lock") {
      at = file;
      const auto content = load(file);
      at = kept;
      const crypto::box mine(my_key(kept, chance), chance);
      at = locked;
      secrets::make(locked, mine.lock({.name = name, .content = content}), secrets::if_possible);
      std::println("{} is ready", locked);
    } else {
      at = locked;
      const auto box = load(locked);
      at = kept;
      const crypto::box mine(secrets::read_key<crypto::box::key>(kept), chance);
      const auto content = mine.open(name, box);
      if (!content) {
        std::println("{} was changed, or is another file, or was locked with another key", locked);
        return 1;
      }
      at = file;
      secrets::make(file, *content, secrets::if_possible); // never over one that is there
      std::println("{} is back", file);
    }
  } catch (const std::exception& e) { // a file, or a key that is none, or no random bytes
    std::println("{}: {}", at, e.what());
    return 1;
  }
}
// guide: end
