// Who is signed in, by a number that nobody can guess: what sessions.cpp does with a real server,
// and sessions_test.cpp with one that it makes up.
#pragma once

#include <print>
#include <string>
#include <string_view>
#include <vtr/charconv/hex.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/memcached/cache.hpp>
#include <vtr/random/entropy.hpp>

using namespace vtr;

inline constexpr auto session_time = 5_min;

// Gives a session's number to whoever has shown who they are.
task<bool> sign_in(auto& net, memcached::cache& sessions, std::string_view name) {
  const auto chance = random::make_key(net.entropy());
  const std::string id =
      std::string(charconv::hex(chance.k0, 16)) + std::string(charconv::hex(chance.k1, 16));
  const auto none = co_await sessions.get("session:" + id);
  if (!co_await sessions.fill(none, name, session_time)) {
    std::println("nobody can sign in now: try again in a moment");
    co_return false;
  }
  std::println("{}", id);
  co_return true;
}

// `id` is what a visitor sent, so it can be anything.
inline task<bool> say_who(memcached::cache& sessions, std::string_view id) {
  const std::string key = "session:" + std::string(id);
  if (memcached::good_key(key)) {
    const auto name = co_await sessions.find(key);
    if (name) {
      std::println("{}", name.text());
      co_return true;
    }
  }
  std::println("nobody: sign in");
  co_return false;
}

inline task<bool> sign_out(memcached::cache& sessions, std::string_view id) {
  const std::string key = "session:" + std::string(id);
  if (memcached::good_key(key)) {
    try {
      co_await sessions.remove_surely(key);
    } catch (const connection_failure&) { // it may be good still, so nobody is told otherwise
      std::println("you may be signed in still: try again, or it ends by itself in 5 minutes");
      co_return false;
    }
  }
  std::println("signed out");
  co_return true;
}
