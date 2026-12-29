// What did somebody change? Two values of one struct are compared member by member, and each
// one that differs is printed under its own name. The struct knows nothing of it, and a member
// that is added to it later is compared too.
#include <cstdio>
#include <string>
#include <tuple>
#include <utility>
#include <vtr/members/members.hpp>

namespace members = vtr::members;

struct settings {
  std::string folder = "/srv/files";
  int workers = 4;
  bool verbose = false;
};

std::string shown(const std::string& text) { return '"' + text + '"'; }
std::string shown(bool on) { return on ? "yes" : "no"; }
std::string shown(int number) { return std::to_string(number); }

template <class T>
void print_changes(const T& before, const T& after) {
  static_assert(members::fault_of<T>() == members::fault::none,
                "print_changes takes a plain struct of at most 32 members");
  constexpr std::size_t count = members::count_of<T>;
  const auto old = members::tie_members<count>(before);
  const auto now = members::tie_members<count>(after);
  const auto look = [&]<std::size_t I>() {
    constexpr auto name = members::name_of<T, I>;
    if (std::get<I>(old) != std::get<I>(now))
      std::printf("%.*s: %s, was %s\n", static_cast<int>(name.size()), name.data(),
                  shown(std::get<I>(now)).c_str(), shown(std::get<I>(old)).c_str());
  };
  [&]<std::size_t... I>(std::index_sequence<I...>) {
    (look.template operator()<I>(), ...);
  }(std::make_index_sequence<count>{});
}

int main() {
  const settings before;
  settings after;
  after.workers = 16;
  after.verbose = true;
  print_changes(before, after);
}
