// A device in the cellar makes its own certificate when it starts for the first time, and is
// the same device each time after that. A laptop that has seen it once knows it again.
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

using vtr::random::system_source;
using vtr::x509_crypto::fingerprint;
using vtr::x509_crypto::own_certificate;

std::vector<std::byte> load(const std::string& name) {
  std::ifstream file(name, std::ios::binary | std::ios::ate);
  std::vector<std::byte> bytes(file ? static_cast<std::size_t>(file.tellg()) : 0);
  if (!file.seekg(0).read(reinterpret_cast<char*>(bytes.data()), std::ssize(bytes)))
    throw std::runtime_error("cannot read " + name);
  return bytes;
}

// A new file, which only its user may read. (Windows has other rights: use a folder there.)
void save(const std::string& name, std::span<const std::byte> bytes) {
  using std::filesystem::perms;
  std::ofstream file(name, std::ios::binary | std::ios::noreplace);
  if (file)
    std::filesystem::permissions(name, perms::owner_read | perms::owner_write);
  file.write(reinterpret_cast<const char*>(bytes.data()), std::ssize(bytes));
  file.close();
  if (!file)
    throw std::runtime_error("cannot write " + name);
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
