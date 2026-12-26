// Runs a program that has to fail, and looks at how it did:
//
//   net::testing::expect_failure(net, ask, web::error::timed_out);
//
// Nothing happens when the program throws that failure. Otherwise this throws, with a text
// that has both, and the time that the program took:
//
//   expected the failure "it took too long", and it was "nobody answers there", after 5 s
#pragma once

#include <concepts>
#include <exception>
#include <string>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/net/network.hpp>
#include <vtr/net/run.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::testing {

// What expect_failure throws: a test's result, and no failure of a library.
class unexpected_end : public std::exception {
public:
  explicit unexpected_end(std::string text) noexcept : text_(std::move(text)) {}
  [[nodiscard]] const char* what() const noexcept override { return text_.c_str(); }

private:
  std::string text_;
};

namespace detail {
// Throws unexpected_end. `threw` is null when the program ended well; `note` goes behind.
[[noreturn]] void ended_otherwise(const std::string& expected, const std::exception_ptr& threw,
                                  time::duration took, const std::string& note);
// The network's, if it has one.
std::string seed_note(const auto& net) {
  if constexpr (requires { net.seed_note(); })
    return net.seed_note();
  else
    return {};
}
// The text of `code`, as the failure would have it.
template <class Code>
std::string text_of(Code code) {
  try {
    vtr::raise<vtr::io_failure>(code); // the kind makes no difference to the text
  } catch (const vtr::failure& e) {
    return e.what();
  }
}
} // namespace detail

// Runs `launch` as net::run does. `code` is a library's (web::error::timed_out) or an errc.
// Throws: unexpected_end when the program ends in another way.
template <network Network, std::invocable<Network&> Launch, class Code>
void expect_failure(Network& net, Launch&& launch, Code code) {
  const time::instant begin = net.loop().now();
  std::exception_ptr threw;
  try {
    (void)net::run(net, std::forward<Launch>(launch));
  } catch (const vtr::failure& e) {
    if (e.is(code))
      return;
    threw = std::current_exception();
  } catch (...) {
    threw = std::current_exception();
  }
  detail::ended_otherwise(detail::text_of(code), threw, net.loop().now() - begin,
                          detail::seed_note(net));
}

} // namespace vtr::net::testing
