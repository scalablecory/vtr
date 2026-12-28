// The spellings that would take a wrong password for a yes and do not compile: a check is not
// raced, where the first answer wins, has no has_value(), and does not become a std::optional or a
// std::expected by `=` or `return`. One refusal per VTR_CASE, each failing with the sentence that
// its CMake test expects (CMakeLists.txt); case 0, what a program writes instead, must compile.
#include <expected>
#include <optional>
#include <string_view>
#include <vtr/exec/when_any.hpp>
#include <vtr/io/within.hpp>
#include <vtr/passwords/keeper.hpp>

using namespace vtr;

task<bool> visitor_gone(io::cancel_token stop);

#if VTR_CASE == 6
// A program's own task around the calls of crypto, in a thread for example.
task<crypto::password_answer> look(io::cancel_token stop);
#endif

task<bool> login(exec::executor& loop, passwords::keeper& passwords, std::string_view typed,
                 std::string_view kept) {
  const auto check = [&](io::cancel_token stop) {
    return passwords.check({.typed = typed, .kept = kept}, stop);
  };
#if VTR_CASE == 0
  const auto answer = co_await io::within(loop, time::seconds(1), check);
  if (answer.stopped())
    co_return false;
  co_return bool(answer);
#elif VTR_CASE == 1
  const auto heard = co_await exec::first_answer(check, visitor_gone);
  co_return bool(heard);
#elif VTR_CASE == 2
  const auto heard = co_await exec::when_any(check, visitor_gone);
  co_return bool(heard);
#elif VTR_CASE == 3
  co_return (co_await check({})).has_value();
#elif VTR_CASE == 4
  co_return crypto::check_password({.typed = typed, .kept = kept}, crypto::weak_cost{{64, 1}})
      .has_value();
#elif VTR_CASE == 5
  // Two lines for one name: the first answer would be that of the wrong one.
  const auto heard = co_await exec::first_answer(check, check);
  co_return bool(heard);
#elif VTR_CASE == 6
  const auto heard = co_await exec::first_answer(look, visitor_gone);
  co_return bool(heard);
#elif VTR_CASE == 7
  const std::optional<passwords::login_answer> answer = co_await check({});
  co_return bool(answer);
#elif VTR_CASE == 8
  const std::expected<passwords::login_answer, int> answer = co_await check({});
  co_return bool(answer);
#elif VTR_CASE == 9
  const std::optional<crypto::password_answer> answer =
      co_await io::within(loop, time::seconds(1), check);
  co_return bool(answer);
#elif VTR_CASE == 10
  const auto look = [&]() -> std::optional<crypto::password_answer> {
    return crypto::check_password({.typed = typed, .kept = kept}, crypto::weak_cost{{64, 1}});
  };
  co_return bool(look());
#endif
}
