// What reading a type with containers takes (memory.hpp, decision 0255 item 9): every byte
// that `operator new` and the store are asked for, against `most_memory`, for the texts that
// take most; a heap that is full; and elements whose constructors throw. This program
// replaces `operator new`, so it is one of its own.
#include <array>
#include <cstddef>
#include <cstdlib>
#include <map>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/json/json.hpp>
#include <vtr/testing/testing.hpp>

namespace {
std::size_t asked = 0;     // bytes asked for since the last reset
std::size_t pieces = 0;    // in how many calls
std::size_t fail_from = 0; // this call and all after it fail; 0: none

// What a container asked its allocator for, when the allocator then asks for `bytes`.
// Microsoft's std::allocator adds a pointer and 31 bytes to a piece of 4096 bytes or more, to
// align it to 32 (its <xmemory>, a release build), and nothing to a smaller one; the others
// add nothing.
constexpr std::size_t without_alignment(std::size_t bytes) {
#ifdef _MSVC_STL_VERSION
  constexpr std::size_t added = sizeof(void*) + 31;
  return bytes >= 4096 + added ? bytes - added : bytes;
#else
  return bytes;
#endif
}
} // namespace

void* operator new(std::size_t bytes) {
  asked += without_alignment(bytes);
  ++pieces;
  if (fail_from != 0 && pieces >= fail_from)
    throw std::bad_alloc();
  if (void* const p = std::malloc(bytes == 0 ? 1 : bytes))
    return p;
  throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

namespace json = vtr::json;
using json::error;

namespace {

// A store that counts what it hands out, and is never full. Its memory is malloc's, which
// `operator new` above does not see, or the same bytes would count twice.
class counting_store {
public:
  counting_store() = default;
  counting_store(const counting_store&) = delete;
  counting_store& operator=(const counting_store&) = delete;
  ~counting_store() {
    while (blocks_ != nullptr)
      std::free(std::exchange(blocks_, blocks_->next));
  }
  void* allocate(std::size_t bytes, std::size_t align) noexcept {
    REQUIRE(align <= alignof(std::max_align_t));
    auto* const made = static_cast<block*>(std::malloc(sizeof(block) + bytes));
    REQUIRE(made != nullptr);
    made->next = std::exchange(blocks_, made);
    last_ = made + 1;
    last_bytes_ = bytes;
    used_ += bytes;
    return made + 1;
  }
  // The bytes handed out, but not those of a refusal's pointer, which come last.
  std::size_t used_without(std::string_view pointer) const {
    return pointer.data() == last_ && last_ != nullptr ? used_ - last_bytes_ : used_;
  }

private:
  struct alignas(std::max_align_t) block {
    block* next;
  };
  block* blocks_ = nullptr;
  const void* last_ = nullptr; // the latest piece, and its size
  std::size_t last_bytes_ = 0;
  std::size_t used_ = 0;
};

struct big { // nothing in it is required
  std::array<char, 1000> room{};
  std::optional<int> number;
  static constexpr auto json = json::fields("n", &big::number);
};
struct folder {
  std::string path;
  std::vector<std::string> skip;
  static constexpr auto json = json::members();
};
struct settings {
  std::string target;
  std::vector<folder> folders;
  std::map<std::string, std::vector<int>> numbers;
  static constexpr auto json =
      json::members(json::or_default(&settings::target, &settings::folders, &settings::numbers));
};
struct limited {
  std::vector<big> list;
  std::string name;
  static constexpr auto json = json::members(json::at_most(3, &limited::list),
                                             json::at_most(20, json::or_default(&limited::name)));
};

std::string repeated(std::string_view open, std::string_view element, std::string_view close,
                     std::size_t bytes) {
  std::string text(open);
  while (text.size() + element.size() + 1 + close.size() <= bytes) {
    text += element;
    text += ',';
  }
  text.back() = close.front();
  text += close.substr(1);
  return text;
}

struct cost {
  std::size_t bytes = 0;
  bool good = false;
  error code{};
};
// What reading `text` as a T asks for, without a refusal's pointer.
template <class T>
cost cost_of(std::string_view text) {
  counting_store store;
  asked = 0;
  const auto got = json::read<T>(text, store);
  const std::size_t heap = asked;
  cost c{heap, got.has_value(), {}};
  c.bytes += store.used_without(got.has_value() ? std::string_view{} : got.error().pointer);
  if (!got.has_value())
    c.code = got.error().code;
  return c;
}

template <class T>
void check_bound(std::string_view text, const char* what) {
  const cost c = cost_of<T>(text);
  const std::size_t most = json::most_memory<T>(text.size());
  if (c.bytes > most) {
    vtr::testing::write(what); // which text, before the check says how much
    vtr::testing::write("\n");
    CHECK_EQ(c.bytes, most);
  }
}

} // namespace

TEST_CASE("json-memory: the count is what a container asks for, and nothing of its allocator's") {
  for (const std::size_t bytes : {1u, 4095u, 4096u, 4134u, 4135u, 100'000u}) {
    asked = 0;
    std::vector<char> list;
    list.reserve(bytes);
    CHECK_EQ(asked, bytes);
  }
  asked = 0;
  counting_store store;
  const void* const first = store.allocate(5000, 8);
  const void* const second = store.allocate(20, 1);
  CHECK_EQ(asked, 0u); // or the store's bytes would count twice
  CHECK_EQ(store.used_without({}), 5020u);
  CHECK_EQ(store.used_without({static_cast<const char*>(second), 5}), 5000u);
  CHECK_EQ(store.used_without({static_cast<const char*>(first), 5}), 5020u);
}

TEST_CASE("json-memory: a list takes its elements' room once, and no more") {
  const cost ints = cost_of<std::vector<int>>("[1,2,3,4,5]");
  CHECK(ints.good);
  CHECK_EQ(ints.bytes, 5 * sizeof(int));
  CHECK_EQ(cost_of<std::vector<int>>(" [ ] ").bytes, 0u);
  // The commas inside a string, a list or an object are not the list's.
  const cost texts = cost_of<std::vector<std::string>>(R"(["a,b","]\",[",",,,,"])");
  CHECK(texts.good);
  CHECK_EQ(texts.bytes, 3 * sizeof(std::string));
  const cost lists = cost_of<std::vector<std::vector<int>>>("[[1,2,3],[],[4]]");
  CHECK(lists.good);
  CHECK_EQ(lists.bytes, 3 * sizeof(std::vector<int>) + 4 * sizeof(int));
  const cost views = cost_of<std::span<const int>>("[1,2,3,4,5]");
  CHECK(views.good);
  CHECK_EQ(views.bytes, 5 * sizeof(int));
}

TEST_CASE("json-memory: the dearest texts take no more than most_memory says") {
  for (const std::size_t bytes : {40u, 100u, 1000u, 20000u}) {
    check_bound<std::vector<int>>(repeated("[", "0", "]", bytes), "ints");
    check_bound<std::vector<bool>>(repeated("[", "true", "]", bytes), "bools");
    check_bound<std::vector<std::string>>(repeated("[", "\"\"", "]", bytes), "empty strings");
    check_bound<std::vector<std::string>>(repeated("[", "\"sixteen letters.\"", "]", bytes),
                                          "strings just past the string's own room");
    check_bound<std::vector<std::string>>(
        repeated("[", R"("\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n\n")", "]", bytes), "escaped strings");
    check_bound<std::vector<big>>(repeated("[", "{}", "]", bytes), "empty structs");
    check_bound<std::vector<std::vector<int>>>(repeated("[", "[0]", "]", bytes), "lists");
    check_bound<std::map<std::string, int>>(repeated("{", "\"\":0", "}", 6), "one name");
    check_bound<std::span<const big>>(repeated("[", "{}", "]", bytes), "structs in the store");
    check_bound<std::span<const std::string_view>>(repeated("[", R"("\n")", "]", bytes),
                                                   "decoded views");
    check_bound<settings>(repeated("{\"folders\":[", R"({"path":"","skip":[]})", "]}", bytes),
                          "folders");
    check_bound<settings>(repeated("{\"folders\":[", R"({"path":"","skip":["",""]})", "]}", bytes),
                          "folders with lists");
    std::string names = "{\"numbers\":{";
    for (int i = 0; names.size() < bytes; ++i)
      names += (i > 0 ? ",\"" : "\"") + std::to_string(i) + "\":[7]";
    check_bound<settings>(names + "}}", "names");
    check_bound<std::string>('"' + std::string(bytes, 'x') + '"', "one string");
  }
  std::string short_names = "{";
  for (int i = 10; i < 100; ++i)
    short_names += (i > 10 ? ",\"" : "\"") + std::to_string(i) + "\":0";
  check_bound<std::map<std::string, int>>(short_names + "}", "short names");
}

TEST_CASE("json-memory: a text that is refused takes no more either") {
  for (const std::string_view element : {"", "0", "{", "[", "\"", "x"}) {
    std::string text = "[";
    for (int i = 0; i < 5000; ++i) {
      text += element;
      text += ',';
    }
    check_bound<std::vector<int>>(text, "ints");
    check_bound<std::vector<big>>(text, "structs");
    check_bound<std::vector<folder>>(text, "folders");
    check_bound<std::span<const big>>(text, "structs in the store");
    check_bound<std::vector<std::vector<int>>>(text, "lists");
  }
}

TEST_CASE("json-memory: at_most refuses before it takes memory, and lowers the bound") {
  const std::string text = repeated("{\"list\":[", "{}", "]}", 4000);
  const cost c = cost_of<limited>(text);
  CHECK(!c.good);
  CHECK(c.code == error::too_long);
  CHECK(c.bytes <= 3 * sizeof(big));
  const cost views = cost_of<std::span<const big>>("[{},{},{},0]"); // refused at its last
  CHECK(!views.good);
  CHECK_EQ(views.bytes, 4 * sizeof(big));
  CHECK(json::most_memory<limited>(64 * 1024) < 4 * sizeof(big));
  CHECK(json::most_memory<std::vector<big>>(64 * 1024) > 20'000 * sizeof(big));
  const std::string name = "{\"list\":[],\"name\":\"" + std::string(100'000, 'x') + "\"}";
  const cost long_name = cost_of<limited>(name);
  CHECK(long_name.code == error::too_long);
  CHECK_EQ(long_name.bytes, 0u);
}

TEST_CASE("json-memory: a bound that no size can hold is the largest size") {
  CHECK_EQ(json::most_memory<std::vector<big>>(~std::size_t{0}), ~std::size_t{0});
  CHECK_EQ(json::most_memory<int>(1000), 0u);
  CHECK_EQ((json::most_memory<json::bounded<int, 8>>(1000)), 0u);
}

TEST_CASE("json-memory: a full heap is a std::bad_alloc, wherever it comes, and nothing is lost") {
  constexpr std::string_view text =
      R"({"target":"a target of more than 15 letters","folders":[{"path":"/home/of/somebody",)"
      R"("skip":["*.object files and others"]}],"numbers":{"a name longer than 15":[1,2,3]}})";
  asked = pieces = 0;
  REQUIRE(json::read<settings>(text).has_value());
  const std::size_t all = pieces;
  REQUIRE(all >= 8);
  for (std::size_t n = 1; n <= all; ++n) {
    pieces = 0;
    fail_from = n;
    bool threw = false;
    try {
      (void)json::read<settings>(text);
    } catch (const std::bad_alloc&) {
      threw = true;
    }
    fail_from = 0;
    CHECK(threw);
  }
  // Writing: the sink cannot throw, so to_text says it in its own words.
  const auto value = json::read<settings>(text);
  pieces = 0;
  fail_from = 2;
  bool refused = false;
  try {
    (void)json::to_text(*value);
  } catch (const vtr::out_of_space& e) {
    refused = e.is(error::overflow);
  }
  fail_from = 0;
  CHECK(refused);
}

namespace {
// Counts itself, and throws from its `fuse`th construction or move.
struct fragile {
  static inline int alive = 0;
  static inline int fuse = 0;
  static void burn() {
    if (fuse > 0 && --fuse == 0)
      throw 7;
  }
  fragile() {
    burn();
    ++alive;
  }
  fragile(fragile&& other) noexcept(false) : number(other.number) {
    burn();
    ++alive;
  }
  fragile(const fragile& other) : number(other.number) {
    burn();
    ++alive;
  }
  fragile& operator=(const fragile&) = default;
  ~fragile() { --alive; }
  int number = 0;
  static constexpr auto json = json::fields("n", &fragile::number);
};
// No container, and a default value that throws.
struct numbered {
  static int next() { throw 7; }
  int number = next();
  static constexpr auto json = json::members();
};
struct fragiles {
  std::vector<fragile> list;
  static constexpr auto json = json::members();
};
} // namespace

TEST_CASE("json-memory: an element whose constructor or move throws leaves nothing behind") {
  constexpr std::string_view text = R"({"list":[{"n":1},{"n":2},{"n":3}]})";
  int throws = 0;
  for (int fuse = 1; fuse < 40; ++fuse) {
    fragile::fuse = fuse;
    try {
      const auto got = json::read<fragiles>(text);
      fragile::fuse = 0;
      REQUIRE(got.has_value());
      CHECK_EQ(got->list[2].number, 3);
    } catch (int seven) {
      CHECK_EQ(seven, 7);
      ++throws;
    }
    fragile::fuse = 0;
    CHECK_EQ(fragile::alive, 0);
  }
  CHECK(throws >= 3);
  CHECK(!noexcept(json::read<fragiles>(text)));
}

TEST_CASE("json-memory: a default value that throws reaches the caller, not std::terminate") {
  REQUIRE(!json::reads_without_throw<numbered>); // else the process ends here
  std::expected<numbered, json::mistake> (*volatile read)(std::string_view) = json::read<numbered>;
  int caught = 0;
  try {
    (void)read(R"({"number":1})");
  } catch (int seven) {
    caught = seven;
  }
  CHECK_EQ(caught, 7);
}
