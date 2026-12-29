// Compiled only in the freestanding profile: crypto's calls that are templates and that no other
// probe makes, as a program without a heap uses them, and passwords' over them.
#include <cstddef>
#include <span>

#include <vtr/crypto/argon2.hpp>
#include <vtr/crypto/blake2b.hpp>
#include <vtr/crypto/passphrase_box.hpp>
#include <vtr/crypto/password.hpp>
#include <vtr/crypto/pbkdf2.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/passwords/keeper.hpp>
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

void crypto_pbkdf2_probe(std::span<std::byte> out, vtr::crypto::input words);

// The key that a protocol asks for, whole and in steps.
void crypto_pbkdf2_probe(std::span<std::byte> out, vtr::crypto::input words) {
  vtr::crypto::pbkdf2<vtr::crypto::sha256>(out, words, "salt", 4096);
  vtr::crypto::pbkdf2_block<vtr::crypto::sha256> block(words, "salt", 4096);
  while (!block.step(1000))
    out[0] ^= std::byte{1};
  out[0] ^= block.result()[0];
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

namespace passwords_freestanding {

vtr::task<bool> sign_up_and_in(vtr::passwords::keeper& passwords, vtr::crypto::input words,
                               vtr::io::cancel_token stop) {
  const auto kept = co_await passwords.keep(words);
  const auto other = co_await passwords.keep(words, stop);
  const auto answer = co_await passwords.check({.typed = words.view(), .kept = kept}, stop);
  if (!other)
    co_return false;
  co_return bool(answer);
}

} // namespace passwords_freestanding

bool passwords_probe(vtr::exec::executor& ex, vtr::crypto::input words,
                     vtr::random::entropy_ref chance);

// The same in slices, on a loop, in memory of the page heap.
bool passwords_probe(vtr::exec::executor& ex, vtr::crypto::input words,
                     vtr::random::entropy_ref chance) {
  constexpr vtr::crypto::weak_cost cost{{.memory_kib = 64, .passes = 3}};
  vtr::passwords::keeper passwords(ex, cost, chance);
  return vtr::exec::run(ex, passwords_freestanding::sign_up_and_in(passwords, words, {}));
}
