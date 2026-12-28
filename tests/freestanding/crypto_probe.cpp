// Compiled only in the freestanding profile: crypto's calls that are templates and that no other
// probe makes, as a program without a heap uses them.
#include <cstddef>
#include <span>

#include <vtr/crypto/argon2.hpp>
#include <vtr/crypto/blake2b.hpp>
#include <vtr/crypto/passphrase_box.hpp>
#include <vtr/crypto/password.hpp>
#include <vtr/random/entropy.hpp>

std::size_t crypto_probe(std::span<std::byte> room, vtr::crypto::input words,
                         vtr::random::entropy_ref chance,
                         std::span<vtr::crypto::argon2_block> memory);

// Locks some text with a passphrase, and opens it in the same room.
std::size_t crypto_probe(std::span<std::byte> room, vtr::crypto::input words,
                         vtr::random::entropy_ref chance,
                         std::span<vtr::crypto::argon2_block> memory) {
  using vtr::crypto::passphrase_box;
  constexpr vtr::crypto::weak_cost cost{{.memory_kib = 64, .passes = 3}};
  const auto mine = passphrase_box::make(words, cost, chance, memory);
  const auto file = mine.lock(room, {.name = "notes", .content = "We meet at 8."});
  const auto opened = passphrase_box::open(room, words, "notes", file, chance, memory);
  if (!opened)
    return static_cast<std::size_t>(*describe(opened.error().why));
  return opened->content.size() + vtr::crypto::blake2b<20>::hash(opened->content).size();
}

bool crypto_password_probe(vtr::crypto::input words, vtr::random::entropy_ref chance,
                           std::span<vtr::crypto::argon2_block> memory);

// Keeps a password, and checks it as a login does.
bool crypto_password_probe(vtr::crypto::input words, vtr::random::entropy_ref chance,
                           std::span<vtr::crypto::argon2_block> memory) {
  constexpr vtr::crypto::weak_cost cost{{.memory_kib = 64, .passes = 3}};
  const auto kept = vtr::crypto::keep_password(words, cost, chance, memory);
  const auto answer =
      vtr::crypto::check_password({.typed = words.view(), .kept = kept}, cost, memory);
  return answer && !answer.outdated();
}
