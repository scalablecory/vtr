// The thermometer in the greenhouse signs what it says, so that nobody else can say it in its
// name: `secrets_key 21.5` prints a signed reading, and `secrets_key` alone the public key, which
// whoever reads them needs.
#include <print>
#include <string>
#include <string_view>
#include <vtr/core/output.hpp>
#include <vtr/crypto/ed25519.hpp>
#include <vtr/crypto/hex.hpp>
#include <vtr/random/system.hpp>
#include <vtr/secrets/system.hpp>

using namespace vtr;
using crypto::ed25519;

int main(int argc, char** argv) {
  std::string file = "greenhouse.key";
  try {
    file = secrets::path_for("greenhouse", "greenhouse.key"); // the same place from every folder
    if (argc == 2) {
      random::system_source chance;
      const ed25519::signer me(secrets::read_or_make_key<ed25519::key>(
          file, chance, [&] { std::println("I made a new key. It is kept in {}", file); }));
      std::println("{} {}", argv[1], crypto::hex(me.sign(std::string_view(argv[1]))).view());
    } else {
      const ed25519::signer me(secrets::read_key<ed25519::key>(file)); // never makes one
      std::println("my public key is {}", crypto::hex(me.public_key()).view());
    }
    return end_of_output();    // whether all of it was written
  } catch (const failure& e) { // there is none, others can read it, the disk is full, ...
    std::println("{}: {}", file, e.what());
    return 1;
  }
}
