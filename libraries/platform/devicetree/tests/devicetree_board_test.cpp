// The questions about a whole board: which nodes are in use, which memory is free, which
// processors there are, where the console is; and a tree at a boot loader's pointer.
#include "fdt_builder.hpp"

#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/devicetree/devicetree.hpp>
#include <vtr/testing/testing.hpp>

namespace dt = vtr::devicetree;
using dt::testing::builder;

namespace {

constexpr std::array boards{"qemu_virt", "qemu_raspi3b", "qemu_raspi4b", "qemu_zcu102",
                            "raspi3b_cprman"};

std::vector<std::byte> seed(const char* name) {
  std::ifstream in(std::string(VTR_DEVICETREE_CORPUS) + "/" + name, std::ios::binary);
  const std::vector<char> raw((std::istreambuf_iterator<char>(in)),
                              std::istreambuf_iterator<char>());
  std::vector<std::byte> bytes(raw.size());
  std::memcpy(bytes.data(), raw.data(), raw.size());
  return bytes;
}

// A root whose children have two address cells and two size cells.
builder rooted() {
  builder tree;
  tree.begin("").prop_cells("#address-cells", {2}).prop_cells("#size-cells", {2});
  return tree;
}

std::string names(const dt::node_range& nodes) {
  std::string all;
  for (const dt::node each : nodes)
    all += std::string(each.name()) + ' ';
  return all;
}

template <std::size_t Room>
std::string text(const std::expected<dt::memory_pieces<Room>, dt::memory_error>& free) {
  if (!free)
    return describe(free.error());
  std::string all;
  for (const dt::memory piece : *free)
    all += std::to_string(piece.address) + "-" + std::to_string(piece.end()) + ' ';
  return all;
}

// UEFI's firmware for QEMU's `virt` uses the clock itself, and says so in the tree that it
// hands on.
std::vector<std::byte> firmware_clock() {
  auto tree = rooted();
  tree.begin("pl031@9010000")
      .prop_strings("compatible", std::string_view("arm,pl031\0arm,primecell", 23))
      .prop_cells("reg", {0, 0x9010000, 0, 0x1000})
      .prop_strings("status", "disabled")
      .end();
  tree.begin("pl011@9000000")
      .prop_strings("compatible", std::string_view("arm,pl011\0arm,primecell", 23))
      .prop_cells("reg", {0, 0x9000000, 0, 0x1000})
      .end();
  return tree.end().finish();
}

} // namespace

TEST_CASE("devicetree: a loop over every node gives what each_node gives, on each board") {
  for (const char* board : boards) {
    const auto bytes = seed(board);
    const auto tree = dt::blob::parse(bytes);
    REQUIRE(tree.has_value());
    std::vector<dt::node> walked, looped;
    tree->each_node([&](const dt::node& each) {
      walked.push_back(each);
      return true;
    });
    for (const dt::node each : tree->nodes(dt::every))
      looped.push_back(each);
    REQUIRE(walked.size() > 5);
    CHECK(looped == walked);
    // The counts that decode a node's `reg` come with it.
    bool same_cells = looped.size() == walked.size();
    for (std::size_t i = 0; same_cells && i < walked.size(); ++i)
      same_cells = looped[i].parent_address_cells() == walked[i].parent_address_cells() &&
                   looped[i].parent_size_cells() == walked[i].parent_size_cells() &&
                   looped[i].name() == walked[i].name();
    CHECK(same_cells);
  }
}

TEST_CASE("devicetree: a node that is not in use hides itself and those below it") {
  auto tree = rooted();
  tree.begin("none").end();
  tree.begin("okay").prop_strings("status", "okay").begin("below").end().end();
  tree.begin("ok").prop_strings("status", "ok").end();
  tree.begin("off").prop_strings("status", "disabled").begin("hidden").end().end();
  tree.begin("kept").prop_strings("status", "reserved").end();
  tree.begin("failed").prop_strings("status", "fail-sss").end();
  tree.begin("cut").prop("status", "okay", 4).end(); // no zero behind it
  tree.begin("last").end();
  const auto bytes = tree.end().finish();
  const auto board = dt::blob::parse(bytes);
  REQUIRE(board.has_value());
  CHECK_EQ(names(board->nodes()), " none okay below ok last ");
  CHECK_EQ(names(board->nodes(dt::every)), " none okay below ok off hidden kept failed cut last ");
  CHECK_EQ(names(board->root().children()), "none okay ok last ");
  CHECK_EQ(names(board->root().children(dt::every)), "none okay ok off kept failed cut last ");
}

TEST_CASE("devicetree: a root that is not in use has no nodes in use") {
  const auto bytes =
      builder().begin("").prop_strings("status", "disabled").begin("a").end().end().finish();
  const auto tree = dt::blob::parse(bytes);
  REQUIRE(tree.has_value());
  CHECK_EQ(names(tree->nodes()), "");
  CHECK_EQ(names(tree->nodes(dt::every)), " a ");
  CHECK_EQ(names(dt::node().children(dt::every)), "");
}

TEST_CASE("devicetree: a clock that the firmware keeps is found with dt::every only") {
  const auto bytes = firmware_clock();
  const auto tree = dt::blob::parse(bytes);
  REQUIRE(tree.has_value());
  CHECK_EQ(names(tree->compatible("arm,pl031")), "");
  CHECK_EQ(names(tree->compatible("arm,pl031", dt::every)), "pl031@9010000 ");
  CHECK_EQ(names(tree->compatible("arm,primecell")), "pl011@9000000 ");
  CHECK_EQ(names(tree->compatible("arm,primecell", dt::every)), "pl031@9010000 pl011@9000000 ");
  CHECK_EQ(names(tree->compatible("")), ""); // no name is not every name
}

TEST_CASE("devicetree: an iterator can be copied, compared and gone on with") {
  const auto bytes = dt::testing::virt_like();
  const auto tree = dt::blob::parse(bytes);
  REQUIRE(tree.has_value());
  CHECK(std::forward_iterator<dt::node_range::iterator>);
  CHECK(std::forward_iterator<dt::memory_range::iterator>);
  const auto nodes = tree->nodes();
  auto here = nodes.begin();
  const auto first = here++;
  CHECK(*first == tree->root());
  CHECK(first == nodes.begin());
  CHECK(here != first);
  CHECK_EQ((*here).name(), "psci");
  CHECK(dt::node_range::iterator() == nodes.end());
  const auto memory = tree->memory();
  auto bank = memory.begin();
  const auto only = bank++;
  CHECK((*only == dt::memory{0x4000'0000, 0x1000'0000}));
  CHECK(only == memory.begin());
  CHECK(bank == memory.end());
}

TEST_CASE("devicetree: a tree at an address is as long as it says, up to a limit") {
  const auto bytes = dt::testing::virt_like();
  // Exactly the tree, on the heap: a read behind it is a fault under ASan.
  const auto words = std::make_unique<std::uint64_t[]>((bytes.size() + 7) / 8);
  auto* const memory = reinterpret_cast<std::byte*>(words.get());
  std::memcpy(memory, bytes.data(), bytes.size());

  const auto tree = dt::blob::at(memory, bytes.size());
  REQUIRE(tree.has_value());
  CHECK(tree->find_path("/psci").has_value());
  CHECK((tree->where() == dt::memory{reinterpret_cast<std::uintptr_t>(memory), bytes.size()}));

  const auto why = [](const std::expected<dt::blob, dt::error>& read) {
    return read ? "read" : describe(read.error());
  };
  CHECK_EQ(std::string_view(why(dt::blob::at(memory, bytes.size() - 1))),
           describe(dt::error::too_short));
  CHECK_EQ(std::string_view(why(dt::blob::at(memory, 39))), describe(dt::error::too_short));
  CHECK_EQ(std::string_view(why(dt::blob::at(nullptr, 2 << 20))), describe(dt::error::bad_magic));

  // A whole tree, but where no boot loader puts one.
  const auto shifted = std::make_unique<std::uint64_t[]>(bytes.size() / 8 + 2);
  auto* const at_four = reinterpret_cast<std::byte*>(shifted.get()) + 4;
  std::memcpy(at_four, bytes.data(), bytes.size());
  CHECK_EQ(std::string_view(why(dt::blob::at(at_four, bytes.size()))),
           describe(dt::error::bad_magic));

  // Behind a wrong first word, the second is no size.
  const auto other = std::make_unique<std::uint64_t[]>(1);
  std::memset(other.get(), 0xff, 8);
  CHECK_EQ(std::string_view(why(dt::blob::at(reinterpret_cast<std::byte*>(other.get()), 1 << 20))),
           describe(dt::error::bad_magic));
}

TEST_CASE("devicetree: a tree's own place ends where the tree does") {
  auto bytes = dt::testing::virt_like();
  const std::size_t size = bytes.size();
  bytes.resize(size + 100);
  const auto tree = dt::blob::parse(bytes);
  REQUIRE(tree.has_value());
  CHECK_EQ(tree->where().size, size);
}

TEST_CASE("devicetree: a property as text is empty when it is missing or no text") {
  const auto bytes = builder()
                         .begin("")
                         .prop_strings("model", "A board")
                         .prop("cut", "abc", 3)
                         .prop_strings("list", std::string_view("one\0two", 7))
                         .end()
                         .finish();
  const auto tree = dt::blob::parse(bytes);
  REQUIRE(tree.has_value());
  CHECK_EQ(tree->root().text("model"), "A board");
  CHECK_EQ(tree->root().text("list"), "one");
  CHECK_EQ(tree->root().text("cut"), "");
  CHECK_EQ(tree->root().text("name"), "");
}

TEST_CASE("devicetree: the memory is every entry of the root's memory nodes in use") {
  auto tree = rooted();
  tree.begin("memory@0")
      .prop_strings("device_type", "memory")
      .prop_cells("reg", {0, 0, 0, 0x1000, 0, 0x5000, 0, 0, 1, 0, 2, 0}) // the second is empty
      .end();
  tree.begin("secram@e000000") // QEMU's `virt` has one, for the secure world
      .prop_strings("device_type", "memory")
      .prop_strings("status", "disabled")
      .prop_cells("reg", {0, 0xe000000, 0, 0x1000000})
      .end();
  tree.begin("nothing").prop_strings("device_type", "memory").end();
  tree.begin("memory@8") // its last entry is cut
      .prop_strings("device_type", "memory")
      .prop_cells("reg", {8, 0, 0, 0x2000, 9, 0, 0})
      .end();
  tree.begin("bus")
      .begin("memory@7")
      .prop_strings("device_type", "memory")
      .prop_cells("reg", {7, 0, 1})
      .end()
      .end();
  const auto bytes = tree.end().finish();
  const auto board = dt::blob::parse(bytes);
  REQUIRE(board.has_value());
  std::vector<dt::memory> found;
  for (const dt::memory piece : board->memory())
    found.push_back(piece);
  CHECK((found == std::vector<dt::memory>{
                      {0, 0x1000}, {0x1'0000'0000, 0x2'0000'0000}, {0x8'0000'0000, 0x2000}}));
}

TEST_CASE("devicetree: free memory is what neither the tree nor the caller keeps") {
  auto tree = rooted();
  tree.reserve(0, 100);
  tree.begin("memory@0")
      .prop_strings("device_type", "memory")
      .prop_cells("reg", {0, 0, 0, 10000})
      .end();
  tree.begin("reserved-memory")
      .prop_cells("#address-cells", {1})
      .prop_cells("#size-cells", {1})
      .prop_cells("ranges", {0x1000, 0, 2000, 0x100});
  tree.begin("moved@1010").prop_cells("reg", {0x1010, 10}).end();  // to 2016
  tree.begin("half@10f8").prop_cells("reg", {0x10f8, 16}).end();   // 4344, as it is
  tree.begin("two").prop_cells("reg", {5000, 10, 5020, 10}).end(); // as they are
  tree.begin("off").prop_strings("status", "disabled").prop_cells("reg", {6000, 5}).end();
  tree.begin("asks").prop_cells("size", {4096}).end();
  tree.end();
  tree.begin("elsewhere").prop_cells("reg", {0, 7000, 0, 100});
  tree.begin("below").prop_cells("reg", {0, 7200, 100}).end().end();
  const auto bytes = tree.end().finish();
  const auto board = dt::blob::parse(bytes);
  REQUIRE(board.has_value());
  CHECK_EQ(text(board->usable_memory()),
           "100-2016 2026-4344 4360-5000 5010-5020 5030-6000 6005-10000 ");
  CHECK_EQ(text(board->usable_memory({{{90, 2000}, {9999, 1}}})),
           "2090-4344 4360-5000 5010-5020 5030-6000 6005-9999 ");
}

TEST_CASE("devicetree: free memory agrees with a map of each byte, for many small boards") {
  std::uint32_t state = 1;
  const auto below = [&](std::uint32_t limit) { // a fixed sequence of numbers
    state = state * 1664525u + 1013904223u;
    return (state >> 16) % limit;
  };
  unsigned wrong = 0, most = 0;
  for (int round = 0; round < 2000; ++round) {
    std::array<bool, 256> free{};
    auto tree = rooted();
    const auto mark = [&](std::uint32_t from, std::uint32_t size, bool value) {
      for (std::uint32_t at = from; at < from + size; ++at)
        free[at] = value;
    };
    for (unsigned bank = 1 + below(5); bank != 0; --bank) {
      const std::uint32_t from = below(200), size = below(56);
      tree.begin("memory@" + std::to_string(bank))
          .prop_strings("device_type", "memory")
          .prop_cells("reg", {0, from, 0, size})
          .end();
      mark(from, size, true);
    }
    for (unsigned kept = below(8); kept != 0; --kept) {
      const std::uint32_t from = below(224), size = 1 + below(31);
      tree.reserve(from, size);
      mark(from, size, false);
    }
    const auto bytes = tree.end().finish();
    const auto board = dt::blob::parse(bytes);
    REQUIRE(board.has_value());
    const auto found = board->usable_memory();
    REQUIRE(found.has_value());
    std::vector<dt::memory> expected; // each run of free bytes: sorted, and none touch
    for (std::uint32_t at = 0; at < free.size(); ++at)
      if (free[at] && (at == 0 || !free[at - 1]))
        expected.push_back({at, 1});
      else if (free[at])
        ++expected.back().size;
    wrong += expected != std::vector<dt::memory>(found->begin(), found->end());
    most = std::max(most, static_cast<unsigned>(found->size()));
  }
  CHECK_EQ(wrong, 0u);
  CHECK(most >= 6); // the boards were not too simple
}

TEST_CASE("devicetree: more pieces than there is room for is a reason, not a part of them") {
  auto tree = rooted();
  for (std::uint32_t bank = 0; bank < 4; ++bank)
    tree.begin("memory@" + std::to_string(bank))
        .prop_strings("device_type", "memory")
        .prop_cells("reg", {0, bank * 100, 0, 50})
        .end();
  const auto bytes = tree.end().finish();
  const auto board = dt::blob::parse(bytes);
  REQUIRE(board.has_value());
  CHECK_EQ(text(board->usable_memory<4>()), "0-50 100-150 200-250 300-350 ");
  CHECK_EQ(text(board->usable_memory<3>()), describe(dt::memory_error::too_many));
  const std::array<dt::memory, 1> hole{{{310, 10}}}, corner{{{300, 10}}};
  CHECK_EQ(text(board->usable_memory<4>(hole)), describe(dt::memory_error::too_many));
  CHECK_EQ(text(board->usable_memory<5>(hole)), "0-50 100-150 200-250 300-310 320-350 ");
  CHECK_EQ(text(board->usable_memory<4>(corner)), "0-50 100-150 200-250 310-350 ");
}

TEST_CASE("devicetree: a reservation that cannot be read is a reason, not free memory") {
  const auto with = [](unsigned size_cells, std::initializer_list<std::uint32_t> reg) {
    auto tree = rooted();
    tree.begin("memory@0")
        .prop_strings("device_type", "memory")
        .prop_cells("reg", {0, 0, 0, 10000})
        .end();
    tree.begin("reserved-memory")
        .prop_cells("#address-cells", {1})
        .prop_cells("#size-cells", {size_cells});
    tree.begin("kept").prop_cells("reg", reg).end().end();
    const auto bytes = tree.end().finish();
    const auto board = dt::blob::parse(bytes);
    return board ? text(board->usable_memory()) : std::string("no tree");
  };
  CHECK_EQ(with(1, {100, 50}), "0-100 150-10000 ");
  CHECK_EQ(with(1, {}), "0-10000 ");
  CHECK_EQ(with(1, {100, 50, 200}), describe(dt::memory_error::bad_reservation)); // no second size
  CHECK_EQ(with(1, {100}), describe(dt::memory_error::bad_reservation));
  CHECK_EQ(with(0, {100}), describe(dt::memory_error::bad_reservation));
  CHECK_EQ(with(3, {100, 0, 0, 50}), describe(dt::memory_error::bad_reservation));
}

TEST_CASE("devicetree: memory and reservations up to the last address") {
  constexpr std::uint32_t top = 0xffff'ffff;
  auto tree = rooted();
  tree.reserve(~std::uint64_t{0} - 99, ~std::uint64_t{0}); // its size runs past the end
  tree.begin("memory@0")
      .prop_strings("device_type", "memory")
      .prop_cells("reg", {top, top - 999, 0, 1000})
      .end();
  const auto bytes = tree.end().finish();
  const auto board = dt::blob::parse(bytes);
  REQUIRE(board.has_value());
  const auto free = board->usable_memory();
  REQUIRE(free.has_value());
  REQUIRE(free->size() == 1);
  CHECK((*free->begin() == dt::memory{~std::uint64_t{0} - 999, 900}));
  CHECK_EQ((*board->memory().begin()).end(), 0u);
}

TEST_CASE("devicetree: a tree full of reservations costs a few steps for each, not their square") {
  // As many entries as 16 MiB hold, all above the memory: each looks at every piece.
  constexpr std::uint32_t entries = (16u << 20) / 16 - 100;
  auto tree = rooted();
  for (std::uint32_t entry = 0; entry < entries; ++entry)
    tree.reserve(10'000 + entry, 1);
  tree.begin("memory@0").prop_strings("device_type", "memory");
  tree.prop_cells("reg", {0, 0, 0, 10, 0, 20, 0, 10, 0, 40, 0, 10, 1, 0, 0, 1}).end();
  const auto bytes = tree.end().finish();
  CHECK(bytes.size() > (15u << 20));
  const auto board = dt::blob::parse(bytes);
  REQUIRE(board.has_value());
  std::uint64_t steps = 0;
  const auto free = board->usable_memory<4>({}, [&] { ++steps; });
  CHECK_EQ(text(free), "0-10 20-30 40-50 4294967296-4294967297 ");
  CHECK(steps >= entries); // it did look
  CHECK(steps <= std::uint64_t{entries} * 4 + 16);
}

TEST_CASE("devicetree: a translation through more windows than there is room for is refused") {
  const auto with = [](std::uint32_t windows) {
    auto tree = rooted();
    tree.begin("memory@0")
        .prop_strings("device_type", "memory")
        .prop_cells("reg", {0, 0, 0, 10000})
        .end();
    std::vector<std::byte> ranges; // window i takes 1000 i to 100 i, 10 long
    for (std::uint32_t window = 0; window < windows; ++window)
      for (const std::uint32_t cell : {1000 * window, 0u, 100 * window, 10u})
        for (int shift = 24; shift >= 0; shift -= 8)
          ranges.push_back(static_cast<std::byte>(cell >> shift));
    tree.begin("reserved-memory")
        .prop_cells("#address-cells", {1})
        .prop_cells("#size-cells", {1})
        .prop("ranges", ranges.data(), ranges.size());
    tree.begin("kept").prop_cells("reg", {3000, 10}).end().end();
    return tree.end().finish();
  };
  const auto four = with(4), five = with(5);
  const auto fits = dt::blob::parse(four), more = dt::blob::parse(five);
  REQUIRE(fits.has_value());
  REQUIRE(more.has_value());
  CHECK_EQ(text(fits->usable_memory<4>()), "0-300 310-10000 ");
  CHECK_EQ(text(more->usable_memory<4>()), describe(dt::memory_error::too_many));
  CHECK_EQ(text(more->usable_memory<5>()), "0-300 310-10000 ");
}

namespace {
// Processors of every kind that `cpus` tells apart.
std::vector<std::byte> many_cpus() {
  auto tree = rooted();
  tree.begin("cpus")
      .prop_cells("#address-cells", {1})
      .prop_cells("#size-cells", {0})
      .prop_strings("enable-method", "psci");
  tree.begin("cpu@0").prop_cells("reg", {0}).end();
  tree.begin("cpu@1").prop_cells("reg", {1}).prop_strings("status", "disabled");
  tree.prop_strings("enable-method", "spin-table").prop_cells("cpu-release-addr", {1, 0xd8}).end();
  tree.begin("core@2").prop_strings("device_type", "cpu").prop_cells("reg", {2, 3});
  tree.prop_strings("status", "okay").prop_cells("cpu-release-addr", {0xe0}).end();
  tree.begin("cpu@1").prop_cells("reg", {1}).end(); // listed twice
  tree.begin("cpu@4").prop_cells("reg", {4}).prop_strings("status", "fail-lockstep").end();
  tree.begin("cpu-map").prop_cells("reg", {9}).end();
  tree.begin("l2-cache").prop_cells("reg", {8}).end();
  tree.end();
  return tree.end().finish();
}
} // namespace

TEST_CASE("devicetree: each processor once, with what starts it and whether it can be used") {
  const auto bytes = many_cpus();
  const auto tree = dt::blob::parse(bytes);
  REQUIRE(tree.has_value());
  std::array<dt::cpu, 5> room;
  const auto [listed, complete] = tree->cpus(room);
  CHECK(complete);
  REQUIRE(listed.size() == 5);
  for (std::size_t i = 0; i < listed.size(); ++i)
    CHECK_EQ(listed[i].id, i);
  CHECK(listed[0].state == dt::cpu_state::in_use);
  CHECK(listed[1].state == dt::cpu_state::waiting);
  CHECK(listed[2].state == dt::cpu_state::in_use);
  CHECK(listed[4].state == dt::cpu_state::unusable);
  CHECK_EQ(listed[0].method, "psci"); // said once, for all of them
  CHECK_EQ(listed[1].method, "spin-table");
  CHECK(!listed[0].release);
  CHECK(listed[1].release == 0x1'0000'00d8u);
  CHECK(listed[3].release == 0xe0u);
  CHECK(listed[3].node == listed[2].node); // one node, two threads
  CHECK_EQ(listed[4].node.name(), "cpu@4");
}

TEST_CASE("devicetree: a list of processors says when it does not have them all") {
  const auto bytes = many_cpus();
  const auto tree = dt::blob::parse(bytes);
  REQUIRE(tree.has_value());
  std::array<dt::cpu, 4> four;
  CHECK_EQ(tree->cpus(four).listed.size(), 4u);
  CHECK(!tree->cpus(four).complete);
  CHECK(!tree->cpus({}).complete);

  // A processor without a number is one that the list lacks.
  auto nameless = rooted();
  nameless.begin("cpus").prop_cells("#address-cells", {1}).prop_cells("#size-cells", {0});
  nameless.begin("cpu@0").prop_cells("reg", {7}).end();
  nameless.begin("cpu").end();
  nameless.begin("cpu@2").prop("reg", nullptr, 0).end().end();
  const auto other = nameless.end().finish();
  const auto board = dt::blob::parse(other);
  REQUIRE(board.has_value());
  const auto found = board->cpus(four);
  REQUIRE(found.listed.size() == 1);
  CHECK_EQ(found.listed[0].id, 7u);
  CHECK(!found.complete);

  const auto none = firmware_clock(); // no /cpus at all
  const auto without = dt::blob::parse(none);
  REQUIRE(without.has_value());
  CHECK(without->cpus(four).listed.empty());
}

TEST_CASE("devicetree: the console by its path or its alias, with its options") {
  const auto with = [](const char* path) {
    auto tree = rooted();
    tree.begin("aliases").prop_strings("serial0", "/uart@1").end();
    tree.begin("uart@1").end();
    tree.begin("chosen");
    if (path)
      tree.prop_strings("stdout-path", path);
    const auto bytes = tree.end().end().finish();
    const auto board = dt::blob::parse(bytes);
    const auto console = board ? board->console() : std::nullopt;
    return console ? std::string(console->node.name()) + '|' + std::string(console->options)
                   : std::string("none");
  };
  CHECK_EQ(with("/uart@1"), "uart@1|");
  CHECK_EQ(with("serial0:115200n8"), "uart@1|115200n8");
  CHECK_EQ(with("serial0:"), "uart@1|");
  CHECK_EQ(with("serial1"), "none");
  CHECK_EQ(with(""), "none");
  CHECK_EQ(with(nullptr), "none");
}

TEST_CASE("devicetree: a buffer is in reach of DMA only as a whole, in one window") {
  auto tree = rooted();
  tree.begin("bus")
      .prop_cells("#address-cells", {1})
      .prop_cells("#size-cells", {1})
      // 0 to 0x1000 at 0xc0000000, and 0x1000 to 0x2000 somewhere else.
      .prop_cells("dma-ranges", {0xc0000000, 0, 0, 0x1000, 0x10000000, 0, 0x1000, 0x1000});
  tree.begin("engine").end().end();
  tree.begin("plain").begin("engine").end().end();
  const auto bytes = tree.end().finish();
  const auto board = dt::blob::parse(bytes);
  REQUIRE(board.has_value());
  const auto engine = *board->find_path("/bus/engine"), plain = *board->find_path("/plain/engine");
  CHECK(board->dma_address(engine, 0x800, 0x800) == 0xc0000800u);
  CHECK(!board->dma_address(engine, 0x800, 0x801)); // goes on, but elsewhere
  CHECK(board->dma_address(engine, 0x1000, 0x1000) == 0x10000000u);
  CHECK(!board->dma_address(engine, 0x1000, 0x1001));
  CHECK(board->dma_address(engine, 0xfff, 0) == 0xc0000fffu);
  constexpr std::uint64_t last = ~std::uint64_t{0};
  CHECK(board->dma_address(plain, last - 9, 10) == last - 9);
  CHECK(!board->dma_address(plain, last - 9, 11)); // past the last address
}

TEST_CASE("devicetree: each state of a processor has words of its own") {
  const std::string_view used = describe(dt::cpu_state::in_use),
                         waiting = describe(dt::cpu_state::waiting),
                         unusable = describe(dt::cpu_state::unusable);
  CHECK(used != waiting);
  CHECK(waiting != unusable);
  CHECK(used != unusable);
}
