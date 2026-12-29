// What the compiler finds of a struct: its members' number, names, types and places, and which
// structs it cannot take.
#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/members/members.hpp>
#include <vtr/testing/testing.hpp>

namespace members = vtr::members;

namespace {

struct point {
  int across;
  int down;
};
struct mixed {
  int id = 7;
  std::string name;
  point where{};                 // a struct counts as one
  std::array<int, 3> three{};    // and so does this
  std::optional<double> perhaps; // whose constructor takes anything
  std::span<const std::byte> bytes;
  std::unique_ptr<int> only_moved;
  bool last_one = true;
};
struct empty {};
struct unicode_name {
  int größe;
};
template <class T>
struct boxed {
  T inside;
};

struct with_constructor {
  explicit with_constructor(int a) : value(a) {}
  int value;
};
struct with_private {
  int open = 0;
  [[nodiscard]] int get() const { return hidden; }

private:
  int hidden = 0;
};
struct with_base : point {
  int deep;
};
struct with_empty_base : empty {
  int deep;
};
struct with_brackets {
  int before;
  char text[4];
};

template <class T, std::size_t... I>
consteval bool each_is_itself(std::index_sequence<I...>) {
  return (std::is_same_v<members::type_of<T, I>, int> && ...);
}

struct widest {
  int a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16;
  int b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16;
};
struct too_wide {
  widest most;
  int a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14, a15, a16;
  int b1, b2, b3, b4, b5, b6, b7, b8, b9, b10, b11, b12, b13, b14, b15, b16;
};

} // namespace

TEST_CASE("members: the count takes each member as one, whatever it is made of") {
  CHECK_EQ(members::count_of<empty>, 0u);
  CHECK_EQ(members::count_of<point>, 2u);
  CHECK_EQ(members::count_of<mixed>, 8u);
  CHECK_EQ(members::count_of<widest>, 32u);
  CHECK_EQ(members::count_of<too_wide>, 33u);
}

TEST_CASE("members: a name is the member's own, in the order of the struct") {
  CHECK(members::name_of<mixed, 0> == "id");
  CHECK(members::name_of<mixed, 1> == "name");
  CHECK(members::name_of<mixed, 2> == "where");
  CHECK(members::name_of<mixed, 5> == "bytes");
  CHECK(members::name_of<mixed, 6> == "only_moved");
  CHECK(members::name_of<mixed, 7> == "last_one");
  CHECK(members::name_of<widest, 31> == "b16");
  CHECK(members::name_of<boxed<std::string>, 0> == "inside");
  struct local {
    int here;
  };
  CHECK(members::name_of<local, 0> == "here");
}

TEST_CASE("members: a name outside ASCII is given as the source has it") {
  CHECK(members::name_of<unicode_name, 0> == "gr\xc3\xb6\xc3\x9f"
                                             "e");
}

TEST_CASE("members: a type is the member's own") {
  CHECK(std::is_same_v<members::type_of<mixed, 1>, std::string>);
  CHECK(std::is_same_v<members::type_of<mixed, 3>, std::array<int, 3>>);
  CHECK(std::is_same_v<members::type_of<mixed, 4>, std::optional<double>>);
  CHECK(each_is_itself<widest>(std::make_index_sequence<32>{}));
}

TEST_CASE("members: the tied references are the members themselves") {
  mixed value;
  const auto tied = members::tie_members<8>(value);
  CHECK(&std::get<0>(tied) == &value.id);
  CHECK(&std::get<3>(tied) == &value.three);
  CHECK(&std::get<7>(tied) == &value.last_one);
  std::get<1>(tied) = "set";
  CHECK(value.name == "set");
  const mixed fixed;
  CHECK((std::is_same_v<std::tuple_element_t<0, decltype(members::tie_members<8>(fixed))>,
                        const int&>));
}

TEST_CASE("members: a pointer to a member is found at its place alone") {
  CHECK(members::is_member_at<0>(&point::across));
  CHECK(!members::is_member_at<1>(&point::across));
  CHECK(members::is_member_at<1>(&point::down));
  CHECK(!members::is_member_at<0>(&mixed::name)); // another type
  CHECK(members::is_member_at<1>(&mixed::name));
}

TEST_CASE("members: what cannot be taken apart is named by its reason") {
  using members::fault;
  CHECK(members::fault_of<empty>() == fault::none);
  CHECK(members::fault_of<point>() == fault::none);
  CHECK(members::fault_of<mixed>() == fault::none);
  CHECK(members::fault_of<widest>() == fault::none);
  CHECK(members::fault_of<int>() == fault::not_plain);
  CHECK(members::fault_of<with_constructor>() == fault::not_plain);
  CHECK(members::fault_of<with_private>() == fault::not_plain);
  CHECK(members::fault_of<with_base>() == fault::has_base);
  CHECK(members::fault_of<with_empty_base>() == fault::has_base);
  CHECK(members::fault_of<too_wide>() == fault::too_many);
  CHECK(members::fault_of<with_brackets>() == fault::bracket_array);
}
