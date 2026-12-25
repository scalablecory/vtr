// <stdexcept> in an image (cxxabi's freestanding/stdexcept, decision 0257 items 16 and 17):
// each of the nine classes is thrown and caught by itself and by its bases, and by no
// other; a literal's text takes no memory, a buffer's is copied, shared by the copies and
// given back with the last; with no memory left the class stays and what() says why the text
// is missing.
#include <cstddef>
#include <exception>
#include <stdexcept>
#include <string_view>
#include <vtr/allocators/pool.hpp>
#include <vtr/platform/platform.hpp>

#include "take_all_memory.hpp"

namespace {
using vtr::platform::print;

// What a failed check prints; its answer goes into the test's.
bool check(bool ok, const char* what) noexcept {
  if (!ok)
    print("std errors: %s\n", what);
  return ok;
}

// The pieces that the pool has given out and not got back.
std::size_t live_pieces() noexcept {
  const auto s = vtr::alloc::default_pool::stats();
  return static_cast<std::size_t>(s.allocations - s.frees);
}

template <class E>
[[gnu::noinline]] void throw_one(const char* text) {
  throw E(text);
}
template <class E>
void (*volatile throw_fn)(const char*) = throw_one<E>;

// Which class's handler takes an E: the nine in the order of their declaration, 0 for none.
template <class E>
int caught_as(const char* text) {
  try {
    throw_fn<E>(text);
  } catch (const std::domain_error&) {
    return 1;
  } catch (const std::invalid_argument&) {
    return 2;
  } catch (const std::length_error&) {
    return 3;
  } catch (const std::out_of_range&) {
    return 4;
  } catch (const std::logic_error&) {
    return 5;
  } catch (const std::range_error&) {
    return 6;
  } catch (const std::overflow_error&) {
    return 7;
  } catch (const std::underflow_error&) {
    return 8;
  } catch (const std::runtime_error&) {
    return 9;
  } catch (const std::exception&) {
    return 0;
  }
  return -1;
}

template <class Base, class E>
bool caught_by(const char* text) {
  try {
    throw_fn<E>(text);
  } catch (const Base& e) {
    return std::string_view(e.what()) == text;
  } catch (...) {
    return false;
  }
  return false;
}

bool each_class() {
  const char* const text = "a text";
  bool ok = caught_as<std::domain_error>(text) == 1 &&
            caught_as<std::invalid_argument>(text) == 2 &&
            caught_as<std::length_error>(text) == 3 && caught_as<std::out_of_range>(text) == 4 &&
            caught_as<std::logic_error>(text) == 5 && caught_as<std::range_error>(text) == 6 &&
            caught_as<std::overflow_error>(text) == 7 &&
            caught_as<std::underflow_error>(text) == 8 && caught_as<std::runtime_error>(text) == 9;
  ok = check(ok, "one was caught as another");
  const bool by_base = caught_by<std::logic_error, std::domain_error>(text) &&
                       caught_by<std::logic_error, std::invalid_argument>(text) &&
                       caught_by<std::logic_error, std::length_error>(text) &&
                       caught_by<std::logic_error, std::out_of_range>(text) &&
                       caught_by<std::runtime_error, std::range_error>(text) &&
                       caught_by<std::runtime_error, std::overflow_error>(text) &&
                       caught_by<std::runtime_error, std::underflow_error>(text) &&
                       caught_by<std::exception, std::runtime_error>(text) &&
                       caught_by<std::exception, std::logic_error>(text);
  return check(by_base, "a base did not catch one, or its text differs") && ok;
}

constexpr char literal[] = "from the image";

char writable[] = "from writable data";

bool texts() {
  const std::size_t before = live_pieces();
  const std::runtime_error own(literal);
  bool ok = check(own.what() == literal && live_pieces() == before, "a literal was copied");
  {
    char buffer[] = "from a buffer";
    const std::runtime_error first(buffer);
    buffer[0] = '#';
    ok = check(std::string_view(first.what()) == "from a buffer", "a buffer was not copied") && ok;
    ok = check(live_pieces() == before + 1, "not one piece for a text") && ok;
    std::runtime_error second(first);
    ok = check(second.what() == first.what() && live_pieces() == before + 1,
               "a copy does not share its text") &&
         ok;
    const std::runtime_error third(writable);
    ok = check(third.what() != writable && live_pieces() == before + 2,
               "writable data was not copied") &&
         ok;
    second = third;
    ok = check(second.what() == third.what() && live_pieces() == before + 2, "assigned") && ok;
    second = own;
    ok = check(second.what() == literal && live_pieces() == before + 2, "a literal assigned") && ok;
    second = first;
    // To itself, with a text that no other has.
    buffer[0] = 'F';
    std::runtime_error alone(buffer);
    std::runtime_error& self = alone;
    alone = self;
    ok = check(std::string_view(alone.what()) == "From a buffer" && live_pieces() == before + 3,
               "assigned to itself") &&
         ok;
  }
  ok = check(live_pieces() == before, "a text was not given back") && ok;
  // The text lives as long as an exception_ptr to it.
  std::exception_ptr kept;
  try {
    char buffer[] = "kept";
    throw_fn<std::length_error>(buffer);
  } catch (const std::length_error&) {
    kept = std::current_exception();
  }
  try {
    std::rethrow_exception(kept);
  } catch (const std::logic_error& e) {
    ok = check(std::string_view(e.what()) == "kept", "a kept one lost its text") && ok;
  }
  kept = nullptr;
  return check(live_pieces() == before, "a kept text was not given back") && ok;
}

bool without_memory() {
  const take_all_memory none;
  const std::size_t before = live_pieces();
  bool ok = false;
  char buffer[] = "from a buffer";
  try {
    throw_fn<std::out_of_range>(buffer);
  } catch (const std::out_of_range& e) {
    ok = std::string_view(e.what()) == "(no memory was left for this error's text)";
  }
  ok = check(ok, "without memory the class or the answer differs");
  // The buffer may be past the image, and this text before it: neither is the image's own.
  char* const low = none.lowest();
  ok = check(low != nullptr, "no piece of memory at all") && ok;
  if (low != nullptr) {
    low[0] = 'a';
    low[1] = '\0';
    const std::runtime_error of_low(low);
    ok = check(of_low.what() != low, "a text in the pool's memory was not copied") && ok;
  }
  ok = check(caught_by<std::runtime_error, std::runtime_error>(literal),
             "without memory a literal is lost") &&
       ok;
  return check(live_pieces() == before, "pieces without memory") && ok;
}

} // namespace

int vtr::platform::app_main() noexcept {
  bool ok = each_class();
  ok = texts() && ok;
  ok = without_memory() && ok;
  print("std errors %s\n", ok ? "ok" : "FAILED");
  return ok ? 0 : 1;
}
