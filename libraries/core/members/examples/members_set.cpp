// Settings from the command line: `workers=16 verbose` sets the members of those names, and a
// word that names none is told, with the names that there are.
#include <charconv>
#include <cstdio>
#include <string_view>
#include <tuple>
#include <utility>
#include <vtr/members/members.hpp>

namespace members = vtr::members;

struct settings {
  int workers = 4;
  int keep_days = 30;
  bool verbose = false;
};

bool take(int& number, std::string_view text) {
  const auto [end, wrong] = std::from_chars(text.data(), text.data() + text.size(), number);
  return wrong == std::errc() && end == text.data() + text.size();
}
bool take(bool& on, std::string_view text) {
  on = text.empty();
  return on;
}

// guide: set
// Whether `name` is a member of `into` that takes `value`.
template <class T>
bool set(T& into, std::string_view name, std::string_view value) {
  static_assert(members::fault_of<T>() == members::fault::none, "set() takes a plain struct");
  const auto all = members::tie_members<members::count_of<T>>(into);
  return [&]<std::size_t... I>(std::index_sequence<I...>) {
    return ((members::name_of<T, I> == name && take(std::get<I>(all), value)) || ...);
  }(std::make_index_sequence<members::count_of<T>>{});
}
// guide: end

int main(int count, char** words) {
  settings wanted;
  for (int i = 1; i < count; ++i) {
    const std::string_view word = words[i];
    const std::size_t equals = word.find('=');
    const auto value = equals < word.size() ? word.substr(equals + 1) : std::string_view();
    if (!set(wanted, word.substr(0, equals), value))
      std::printf("\"%s\" is no setting: workers=N, keep_days=N or verbose\n", words[i]);
  }
  std::printf("%d workers, %d days, %s\n", wanted.workers, wanted.keep_days,
              wanted.verbose ? "verbose" : "quiet");
}
