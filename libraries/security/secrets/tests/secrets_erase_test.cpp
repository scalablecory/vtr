// What secrets gives back to the heap: no freed block still holds the secret. It replaces
// `operator new`, so it is a program of its own.
#include "made_up_files.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <new>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/secrets/bytes.hpp>
#include <vtr/secrets/console_calls.hpp>
#include <vtr/secrets/file_calls.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {

constexpr std::string_view secret = "correct-horse-battery-staple";

// In front of each block of this program: how long it is.
constexpr std::size_t in_front = alignof(std::max_align_t);
// How many freed blocks still held the secret.
std::size_t left_behind = 0;

void give_back(void* at) noexcept {
  if (at == nullptr)
    return;
  char* const whole = static_cast<char*>(at) - in_front;
  std::size_t size = 0;
  std::memcpy(&size, whole, sizeof size);
  if (std::string_view(static_cast<const char*>(at), size).contains(secret))
    ++left_behind;
  std::free(whole);
}

std::span<const std::byte> secret_bytes() { return std::as_bytes(std::span(secret)); }

} // namespace

void* operator new(std::size_t size) {
  char* const whole = static_cast<char*>(std::malloc(size + in_front));
  if (whole == nullptr)
    throw std::bad_alloc();
  std::memcpy(whole, &size, sizeof size);
  return whole + in_front;
}
void operator delete(void* at) noexcept { give_back(at); }
void operator delete(void* at, std::size_t) noexcept { give_back(at); }

namespace {

// How many blocks with the secret `f` gave back.
template <class F>
std::size_t left_by(F&& f) {
  left_behind = 0;
  f();
  return left_behind;
}

// Keys that a person types.
struct keys {
  std::string_view input;
  std::size_t at = 0;
  static bool person() { return true; }
  static bool hide() { return true; }
  static void show() noexcept {}
  secrets::typed read() {
    if (at == input.size())
      return {secrets::typed::what::end};
    return {secrets::typed::what::byte, static_cast<std::byte>(input[at++])};
  }
  static bool waiting() { return false; }
  static void forget() {}
  static void say(std::string_view) {}
  static void interrupt() {}
};

} // namespace

TEST_CASE("secrets erase: the test sees a block that was not erased") {
  CHECK_EQ(left_by([] {
             const std::vector<std::byte> open(secret_bytes().begin(), secret_bytes().end());
             CHECK_EQ(open.size(), secret.size());
           }),
           1u);
}

TEST_CASE("secrets erase: bytes are zeros before their memory goes back") {
  CHECK_EQ(left_by([] { CHECK_EQ(secrets::bytes(secret_bytes()).text(), secret); }), 0u);
  CHECK_EQ(left_by([] {
             secrets::bytes one(secret_bytes()), other(secret_bytes());
             one = std::move(other); // the old ones of `one`
             const secrets::bytes third = std::move(one);
             const secrets::bytes longer = third.resized(100);
             CHECK(longer.text().starts_with(secret));
           }),
           0u);
}

TEST_CASE("secrets erase: reading a file and making one leave nothing in the heap") {
  secrets::testing::made_up_disk disk;
  // Longer than the first piece of memory for it, which then goes back.
  std::string longer(secret);
  longer.resize(5000, 'x');
  disk.put("key", longer);
  const auto draw = [] { return secrets::bytes(secret_bytes()); };
  CHECK_EQ(left_by([&] {
             CHECK_EQ(secrets::file_steps::read_or_make(disk, "key", draw).content.size(), 5000u);
             CHECK(secrets::file_steps::read_or_make(disk, "new", draw).made);
           }),
           0u);
}

TEST_CASE("secrets erase: a typed passphrase leaves nothing in the heap") {
  const std::string line = std::string(secret) + "\r" + std::string(secret) + "\r";
  CHECK_EQ(left_by([&] {
             keys once{.input = line};
             CHECK_EQ(secrets::console_steps::ask(once, "").text(), secret);
             keys twice{.input = line};
             CHECK_EQ(secrets::console_steps::ask_new(twice, "").text(), secret);
           }),
           0u);
}
