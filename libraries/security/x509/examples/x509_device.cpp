// A device in the cellar makes its own certificate when it starts for the first time, and is
// the same device each time after that. A laptop that has seen it once knows it again.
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
#include <vtr/random/system.hpp>
#include <vtr/x509-crypto/own_certificate.hpp>
#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#endif

using vtr::random::system_source;
using vtr::x509_crypto::fingerprint;
using vtr::x509_crypto::own_certificate;

std::vector<std::byte> load(const std::string& name) {
  if (!std::filesystem::is_regular_file(name)) // a folder opens too, and has no bytes
    throw std::runtime_error("cannot read " + name);
  std::ifstream file(name, std::ios::binary);
  std::array<char, 4096> room; // for a key or a certificate, and more
  file.read(room.data(), room.size());
  if (!file.eof() || file.bad())
    throw std::runtime_error("cannot read " + name);
  const auto bytes = std::as_bytes(std::span(room).first(std::size_t(file.gcount())));
  return {bytes.begin(), bytes.end()};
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

// A card from a camera knows no rights, and then everybody has them all.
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
    throw std::runtime_error("cannot make " + name);
  const bool open_to_all = others_can_read(file);
  const bool written =
      !open_to_all && std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
  if (std::fclose(file) != 0 || !written) { // half a file would pass for a whole one
    std::filesystem::remove(name);
    throw std::runtime_error("cannot write " + name +
                             (open_to_all ? ": others could read it here" : ": is the disk full?"));
  }
}

// guide: keep
struct identity {
  own_certificate::key key; // TLS signs with it; nobody else may have it
  std::vector<std::byte> certificate;
};

// Made once, both, and read back in every run after that.
identity who_am_i(system_source& chance) {
  if (std::filesystem::exists("heating.key"))
    return {own_certificate::key::from_bytes(load("heating.key")), load("heating.der")};
  std::filesystem::remove("heating.der"); // of a first start that did not come to its end
  const auto key = own_certificate::key::generate(chance);
  save("heating.der", own_certificate("heating.local", key, chance).der());
  save("heating.key", key.view()); // last: when it is there, both are
  return {key, load("heating.der")};
}
// guide: end

// guide: use
int main() try {
  system_source chance;
  const identity me = who_am_i(chance);
  // What the device shows on its display, and a browser among the certificate's details.
  std::println("SHA-256 {}", fingerprint(me.certificate).view());

  // The laptop kept this at the first visit, after somebody had compared it.
  const fingerprint known(me.certificate);
  const auto say = [&](std::string_view who, std::span<const std::byte> shown) {
    std::println("{}: {}", who, fingerprint(shown) == known ? "the known certificate" : "STRANGER");
  };
  say("the device", me.certificate);
  const own_certificate false_one("heating.local", own_certificate::key::generate(chance), chance);
  say("another of that name", false_one.der());
} catch (const std::exception& e) { // a file, or a key that is none, or no random bytes
  std::println(stderr, "{}", e.what());
  return 1;
}
// guide: end
