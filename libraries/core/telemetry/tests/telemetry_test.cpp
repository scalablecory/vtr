#include <limits>
#include <memory>
#include <new>
#include <string>
#include <vtr/telemetry/counters.hpp>
#include <vtr/telemetry/histogram.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace tel = vtr::telemetry;

namespace {
void append(void* ctx, std::string_view s) noexcept { static_cast<std::string*>(ctx)->append(s); }
} // namespace

TEST_CASE("telemetry: dump writes one line per counter") {
  const vtr::telemetry::counter c[] = {{"zero", 0}, {"max", ~std::uint64_t{0}}, {"seven", 7}};
  std::string out;
  vtr::telemetry::dump("g", c, append, &out);
  CHECK_EQ(out, std::string("g.zero 0\ng.max 18446744073709551615\ng.seven 7\n"));
}

TEST_CASE("telemetry: an overlong name is cut, the value is kept") {
  const std::string name(200, 'n');
  const vtr::telemetry::counter c[] = {{name, 42}};
  std::string out;
  vtr::telemetry::dump("group", c, append, &out);
  CHECK(out.size() <= 128);
  CHECK(out.ends_with(" 42\n") || out.ends_with("n42\n"));
}

TEST_CASE("telemetry: a gauge is marked, a counter is not") {
  const vtr::telemetry::metric m[] = {{"requests", 5}, vtr::telemetry::gauge("active", 3)};
  std::string out;
  vtr::telemetry::dump("http", m, append, &out);
  CHECK_EQ(out, std::string("http.requests 5\nhttp.active 3 gauge\n"));
}

TEST_CASE("telemetry: an overlong gauge name is cut, the value and the kind are kept") {
  const std::string name(200, 'n');
  const vtr::telemetry::metric m[] = {vtr::telemetry::gauge(name, ~std::uint64_t{0})};
  std::string out;
  vtr::telemetry::dump("group", m, append, &out);
  CHECK(out.size() <= vtr::telemetry::max_line);
  CHECK(out.ends_with(" 18446744073709551615 gauge\n"));
}

TEST_CASE("telemetry: bytes outside the name alphabet are written as underscores") {
  const vtr::telemetry::metric m[] = {{"bad name\n7", 1}};
  std::string out;
  vtr::telemetry::dump("Pool.x", m, append, &out);
  CHECK_EQ(out, std::string("_ool.x.bad_name_7 1\n"));
}

TEST_CASE("telemetry: report composes sources in order") {
  std::string out;
  const vtr::telemetry::text_emitter emit{append, &out};
  auto a = [](auto& e) {
    const vtr::telemetry::metric m[] = {{"x", 1}};
    e("a", std::span<const vtr::telemetry::metric>(m));
  };
  auto b = [](auto& e) {
    const vtr::telemetry::metric m[] = {vtr::telemetry::gauge("y", 2)};
    e("b", std::span<const vtr::telemetry::metric>(m));
  };
  vtr::telemetry::report(emit, a, b);
  CHECK_EQ(out, std::string("a.x 1\nb.y 2 gauge\n"));
}

TEST_CASE("telemetry: accumulate adds per-core metrics and saturates") {
  vtr::telemetry::metric total[] = {{"x", 1}, vtr::telemetry::gauge("y", ~std::uint64_t{0} - 1)};
  const vtr::telemetry::metric core[] = {{"x", 4}, vtr::telemetry::gauge("y", 5)};
  REQUIRE(vtr::telemetry::accumulate(total, core));
  CHECK_EQ(total[0].value, 5u);
  CHECK_EQ(total[1].value, ~std::uint64_t{0});
}

TEST_CASE("telemetry: a peak is marked and accumulates as the largest, not the sum") {
  std::string out;
  const vtr::telemetry::metric one[] = {vtr::telemetry::peak("ready_high_water", 7)};
  vtr::telemetry::dump("exec", one, append, &out);
  CHECK_EQ(out, std::string("exec.ready_high_water 7 peak\n"));
  vtr::telemetry::metric total[] = {{"n", 2}, vtr::telemetry::peak("hw", 9)};
  const vtr::telemetry::metric core1[] = {{"n", 3}, vtr::telemetry::peak("hw", 4)};
  const vtr::telemetry::metric core2[] = {{"n", 1}, vtr::telemetry::peak("hw", 12)};
  REQUIRE(vtr::telemetry::accumulate(total, core1));
  CHECK_EQ(total[1].value, 9u);
  REQUIRE(vtr::telemetry::accumulate(total, core2));
  CHECK_EQ(total[0].value, 6u);
  CHECK_EQ(total[1].value, 12u);
  const vtr::telemetry::metric as_counter[] = {{"n", 1}, {"hw", 1}};
  CHECK(!vtr::telemetry::accumulate(total, as_counter));
}

TEST_CASE("telemetry: accumulate refuses lists that do not match") {
  vtr::telemetry::metric total[] = {{"x", 1}};
  const vtr::telemetry::metric other_name[] = {{"z", 4}};
  const vtr::telemetry::metric other_kind[] = {vtr::telemetry::gauge("x", 4)};
  const vtr::telemetry::metric longer[] = {{"x", 4}, {"y", 1}};
  CHECK(!vtr::telemetry::accumulate(total, other_name));
  CHECK(!vtr::telemetry::accumulate(total, other_kind));
  CHECK(!vtr::telemetry::accumulate(total, longer));
  CHECK_EQ(total[0].value, 1u);
}

TEST_CASE("telemetry: a gauge keeps its sign") {
  constexpr std::int64_t least = std::numeric_limits<std::int64_t>::min();
  const int freezer = -18;
  const tel::metric m[] = {tel::gauge("freezer", freezer), tel::gauge("least", least),
                           tel::gauge("zero", 0), tel::gauge("small", std::int8_t{-1})};
  std::string out;
  tel::dump("c", m, append, &out);
  CHECK_EQ(out, std::string("c.freezer -18 gauge\nc.least -9223372036854775808 gauge\n"
                            "c.zero 0 gauge\nc.small -1 gauge\n"));
  // The longest line there can be: the name is cut, not the number.
  const std::string name(200, 'n');
  const tel::metric longest[] = {{name, ~std::uint64_t{0}, tel::kind::gauge_below_zero}};
  out.clear();
  tel::dump("group", longest, append, &out);
  CHECK_EQ(out.size(), tel::max_line);
  CHECK(out.ends_with(" -18446744073709551615 gauge\n"));
}

TEST_CASE("telemetry: accumulate adds gauges across zero") {
  const auto sum = [](auto one, auto other) {
    tel::metric total[] = {tel::gauge("x", one)};
    const tel::metric from[] = {tel::gauge("x", other)};
    REQUIRE(tel::accumulate(total, from));
    std::string out;
    tel::dump("g", total, append, &out);
    return out;
  };
  CHECK_EQ(sum(-5, 3), std::string("g.x -2 gauge\n"));
  CHECK_EQ(sum(-3, 5u), std::string("g.x 2 gauge\n"));
  CHECK_EQ(sum(5u, -3), std::string("g.x 2 gauge\n"));
  CHECK_EQ(sum(3, -5), std::string("g.x -2 gauge\n"));
  CHECK_EQ(sum(-3, -5), std::string("g.x -8 gauge\n"));
  CHECK_EQ(sum(-3, 3), std::string("g.x 0 gauge\n"));
  CHECK_EQ(sum(3, -3), std::string("g.x 0 gauge\n"));
  tel::metric zeros[] = {{"n", 0}};
  const tel::metric more[] = {{"n", 0}};
  REQUIRE(tel::accumulate(zeros, more));
  CHECK(zeros[0].kind == tel::kind::counter); // two zeros of a counter are no gauge
}

namespace {
struct office {
  void report(auto& emit) const {
    emit("tickets", tel::counter("sold", 7), tel::gauge("free", 73), tel::peak("line", 4));
    const tel::metric list[] = {{"refused", 1}};
    emit("tickets", list);
  }
};
} // namespace

TEST_CASE("telemetry: a source names its numbers on the spot, or gives a list") {
  std::string page = "status\n";
  tel::report(tel::text(page), office{}, [](auto& emit) { emit("door", tel::counter("in", 2)); });
  CHECK_EQ(page, std::string("status\ntickets.sold 7\ntickets.free 73 gauge\n"
                             "tickets.line 4 peak\ntickets.refused 1\ndoor.in 2\n"));
  // An emitter of the program's own takes lists alone, and gets both.
  int groups = 0;
  tel::report([&](std::string_view, std::span<const tel::metric>) { ++groups; }, office{});
  CHECK_EQ(groups, 2);
}

namespace {
// Memory for `left` more blocks, and then none.
template <class T>
struct scarce {
  using value_type = T;
  int* left;
  explicit scarce(int& blocks) : left(&blocks) {}
  template <class U>
  scarce(const scarce<U>& other) : left(other.left) {}
  T* allocate(std::size_t n) {
    if (*left == 0)
      throw std::bad_alloc{};
    --*left;
    return std::allocator<T>{}.allocate(n);
  }
  void deallocate(T* block, std::size_t n) { std::allocator<T>{}.deallocate(block, n); }
  bool operator==(const scarce&) const = default;
};
} // namespace

TEST_CASE("telemetry: text() passes on that the page's memory is refused") {
  int blocks = 1;
  std::basic_string<char, std::char_traits<char>, scarce<char>> page{scarce<char>(blocks)};
  const auto source = [](auto& emit) {
    for (int i = 0; i < 100; ++i)
      emit("a_group_with_a_name", tel::counter("and_a_long_number", 1));
  };
  bool caught = false;
  try {
    tel::report(tel::text(page), source);
  } catch (const std::bad_alloc&) {
    caught = true;
  }
  CHECK(caught);
  CHECK(page.starts_with("a_group_with_a_name.and_a_long_number 1\n")); // what fitted stays
  CHECK(page.ends_with(" 1\n"));
}

TEST_CASE("telemetry: a histogram counts what lies up to each step") {
  tel::histogram<3> waited{30, 60, 300};
  std::string out;
  const auto source = [&](auto& emit) { waited.report(emit, "waited_seconds"); };
  tel::report(tel::text(out), source);
  CHECK_EQ(out, std::string("waited_seconds.up_to_30 0\nwaited_seconds.up_to_60 0\n"
                            "waited_seconds.up_to_300 0\nwaited_seconds.count 0\n"
                            "waited_seconds.sum 0\n"));
  for (const std::uint64_t seconds : {0u, 30u, 31u, 60u, 61u, 300u, 301u, 1000u})
    waited.add(seconds);
  out.clear();
  tel::report(tel::text(out), source);
  CHECK_EQ(out, std::string("waited_seconds.up_to_30 2\nwaited_seconds.up_to_60 4\n"
                            "waited_seconds.up_to_300 6\nwaited_seconds.count 8\n"
                            "waited_seconds.sum 1783\n"));
}

TEST_CASE("telemetry: a histogram at the ends of 64 bits") {
  constexpr std::uint64_t most = ~std::uint64_t{0};
  tel::histogram ends{0, 10, most};
  ends.add(0);
  ends.add(most);
  ends.add(1);
  std::string out;
  tel::report(tel::text(out), [&](auto& emit) { ends.report(emit, "ends"); });
  CHECK_EQ(out, std::string("ends.up_to_0 1\nends.up_to_10 2\nends.up_to_18446744073709551615 3\n"
                            "ends.count 3\nends.sum 18446744073709551615\n"));
}

TEST_CASE("telemetry: two histograms with the same steps add up") {
  constexpr std::uint64_t most = ~std::uint64_t{0};
  tel::histogram one{10, 20}, two{10, 20}, other{10, 21};
  one.add(5u);
  two.add(15u);
  two.add(30u);
  REQUIRE(accumulate(one, two));
  const auto page = [&] {
    std::string out;
    one.report(tel::text(out), "h");
    return out;
  };
  const std::string sum = "h.up_to_10 1\nh.up_to_20 2\nh.count 3\nh.sum 50\n";
  CHECK_EQ(page(), sum);
  CHECK(!accumulate(one, other)); // other steps: nothing is changed
  CHECK_EQ(page(), sum);
  two.add(most);
  REQUIRE(accumulate(one, two));
  CHECK(page().ends_with("h.count 6\nh.sum 18446744073709551615\n"));
}

TEST_CASE("telemetry: two numbers are equal in name, kind and value") {
  CHECK(tel::gauge("x", -18) == tel::gauge("x", -18));
  CHECK(tel::gauge("x", -18) != tel::gauge("x", 18));
  CHECK(tel::gauge("x", 18) != tel::counter("x", 18));
  CHECK(tel::counter("y", 18) != tel::counter("x", 18));
}

TEST_CASE("telemetry: a histogram's steps rise and are not negative") {
  volatile int first = 30;
  volatile int second = 30;
  const auto two = [&] { (void)tel::histogram<2>(int{first}, int{second}); };
  const auto one = [&] { (void)tel::histogram<1>(int{second}); };
  CHECK(vtr::testing::panics(two));
  second = -1;
  CHECK(vtr::testing::panics(one));
  second = 31;
  two(); // rises, so nothing ends
}

TEST_CASE("telemetry: nothing is written for no counters") {
  std::string out;
  vtr::telemetry::dump("g", {}, append, &out);
  CHECK(out.empty());
}
