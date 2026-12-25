// What a starting kernel asks: which tables there are, which memory and processors belong
// together, where a legacy interrupt arrives, which processors to start, where the root
// pointer is. The machines are built here, record by record.
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/acpi/acpi.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {
using bytes = std::vector<std::byte>;

template <class T>
void add(bytes& to, T value) {
  const std::size_t at = to.size();
  to.resize(at + sizeof value);
  std::memcpy(to.data() + at, &value, sizeof value);
}
template <class T>
void set(bytes& in, std::size_t at, T value) {
  std::memcpy(in.data() + at, &value, sizeof value);
}
// Makes the byte at `field` the one with which `count` bytes from `at` on sum up to 0.
void seal(bytes& in, std::size_t at, std::size_t count, std::size_t field) {
  in[at + field] = std::byte{0};
  std::uint8_t sum = 0;
  for (std::size_t i = at; i < at + count; ++i)
    sum = static_cast<std::uint8_t>(sum + std::to_integer<std::uint8_t>(in[i]));
  in[at + field] = static_cast<std::byte>(-sum);
}

// A table with its header, `gap` bytes that the tests do not look at, and `records`.
bytes sealed(std::string_view name, std::size_t gap, const bytes& records,
             std::uint8_t revision = 2) {
  bytes all(36 + gap);
  std::memcpy(all.data(), name.data(), 4);
  all.insert(all.end(), records.begin(), records.end());
  set(all, 4, static_cast<std::uint32_t>(all.size()));
  set(all, 8, revision);
  seal(all, 0, all.size(), 9);
  return all;
}
bytes madt(const bytes& records) { return sealed("APIC", 8, records); }
bytes srat(const bytes& records, std::uint8_t revision = 2) {
  return sealed("SRAT", 12, records, revision);
}

// A machine with these tables behind an XSDT, or behind an RSDT.
struct computer {
  explicit computer(const std::vector<bytes>& tables, bool old = false) : memory(0x100) {
    bytes list;
    std::uint64_t at = 0x100 + 36 + tables.size() * (old ? 4 : 8);
    for (const bytes& table : tables) {
      old ? add(list, static_cast<std::uint32_t>(at)) : add(list, at);
      at += table.size();
    }
    const bytes root = sealed(old ? "RSDT" : "XSDT", 0, list);
    memory.insert(memory.end(), root.begin(), root.end());
    for (const bytes& table : tables)
      memory.insert(memory.end(), table.begin(), table.end());
    std::memcpy(&memory[0x20], "RSD PTR ", 8);
    set(memory, 0x20 + 15, static_cast<std::uint8_t>(old ? 0 : 2));
    set(memory, 0x20 + 16, std::uint32_t{0x100});
    set(memory, 0x20 + 20, std::uint32_t{36});
    set(memory, 0x20 + 24, std::uint64_t{0x100});
    seal(memory, 0x20, 20, 8);
    seal(memory, 0x20, 36, 32);
  }
  bytes memory;
};

// Its tables, through a translation that captures.
auto read(const computer& pc) {
  acpi::basic_tables found([&pc](std::uint64_t at, std::size_t size) -> const std::byte* {
    return at <= pc.memory.size() && size <= pc.memory.size() - at ? &pc.memory[at] : nullptr;
  });
  CHECK(found.init(0x20).has_value());
  return found;
}

std::string names(const auto& tables) {
  std::string all;
  for (const acpi::table table : tables)
    all += std::string(table.name()) + ' ';
  return all;
}

// Records, as the specification lays them out.
void local_apic(bytes& to, std::uint8_t id, std::uint32_t flags) {
  for (const std::uint8_t byte : {std::uint8_t{0}, std::uint8_t{8}, id, id})
    add(to, byte);
  add(to, flags);
}
void io_apic(bytes& to, std::uint32_t address, std::uint32_t first) {
  add(to, std::uint32_t{0x0000'0c01});
  add(to, address);
  add(to, first);
}
void moved(bytes& to, std::uint8_t irq, std::uint32_t global, std::uint16_t flags,
           std::uint8_t bus = 0) {
  for (const std::uint8_t byte : {std::uint8_t{2}, std::uint8_t{10}, bus, irq})
    add(to, byte);
  add(to, global);
  add(to, flags);
}
void bank(bytes& to, std::uint32_t node, std::uint64_t address, std::uint64_t size,
          std::uint32_t flags) {
  add(to, std::uint8_t{1});
  add(to, std::uint8_t{40});
  add(to, node);
  add(to, std::uint16_t{0});
  add(to, address);
  add(to, size);
  add(to, std::uint32_t{0});
  add(to, flags);
  add(to, std::uint64_t{0});
}
void near(bytes& to, std::uint8_t id, std::uint32_t node, std::uint32_t flags) {
  for (const std::uint8_t byte :
       {std::uint8_t{0}, std::uint8_t{16}, static_cast<std::uint8_t>(node), id})
    add(to, byte);
  add(to, flags);
  add(to, (node & 0xffff'ff00) | 0x77); // the low byte is another field
  add(to, std::uint32_t{0});
}
void near_x2(bytes& to, std::uint32_t id, std::uint32_t node, std::uint32_t flags) {
  add(to, std::uint32_t{0x0000'1802});
  for (const std::uint32_t word : {node, id, flags, 0u, 0u})
    add(to, word);
}

std::string text(const std::optional<acpi::interrupt_pin>& pin) {
  if (!pin)
    return "none";
  return std::to_string(pin->io_apic) + "/" + std::to_string(pin->pin) +
         (pin->level ? " level" : " edge") + (pin->active_low ? " low" : " high");
}
} // namespace

TEST_CASE("acpi: a loop over the tables gives each whole one, by name") {
  const std::vector<bytes> tables = {sealed("FACP", 8, {}), sealed("SSDT", 4, {}),
                                     sealed("SSDT", 9, {}), madt({})};
  for (const bool old : {false, true}) {
    computer pc(tables, old);
    CHECK_EQ(names(read(pc)), "FACP SSDT SSDT APIC ");
    // One that is damaged is not there, and those behind it are.
    const std::size_t second = 0x100 + 36 + 4 * (old ? 4 : 8) + 44;
    pc.memory[second + 20] ^= std::byte{1};
    CHECK_EQ(names(read(pc)), "FACP SSDT APIC ");
    pc.memory[0x100 + 20] ^= std::byte{1}; // the list
    const acpi::basic_tables none(
        [](std::uint64_t, std::size_t) -> const std::byte* { return nullptr; });
    CHECK_EQ(names(none), "");
  }
  const computer empty{std::vector<bytes>{}};
  CHECK_EQ(names(read(empty)), "");
}

TEST_CASE("acpi: an iterator over tables or records can be copied and gone on with") {
  bytes records;
  local_apic(records, 1, 1);
  local_apic(records, 2, 1);
  const computer pc({madt(records), sealed("HPET", 20, {})});
  const auto tables = read(pc);
  auto here = tables.begin();
  const auto first = here++;
  CHECK_EQ((*first).name(), "APIC");
  CHECK_EQ((*here).name(), "HPET");
  CHECK(first == tables.begin());
  CHECK(first != here);
  CHECK(++here == std::default_sentinel);

  const auto range = acpi::entries((*first).bytes());
  auto record = range.begin();
  const auto old = record++;
  CHECK(old == range.begin());
  CHECK(old != record);
  CHECK_EQ(acpi::load<std::uint8_t>(&(*record).bytes[3]), 2u);
  CHECK(++record == std::default_sentinel);
  static_assert(std::forward_iterator<decltype(here)>);
  static_assert(std::forward_iterator<decltype(record)>);
  static_assert(std::forward_iterator<decltype(tables.memory_nodes().begin())>);
}

TEST_CASE("acpi: the records of a table end where one of them is wrong") {
  bytes records;
  local_apic(records, 1, 1);
  io_apic(records, 5, 0);
  const auto count = [](const bytes& table) {
    // On the heap at its size, for AddressSanitizer to see a read past its end.
    const std::unique_ptr<std::byte[]> exact(new std::byte[table.size()]);
    std::ranges::copy(table, exact.get());
    const auto all = acpi::entries(std::span(exact.get(), table.size()));
    return std::distance(all.begin(), std::ranges::next(all.begin(), all.end()));
  };
  CHECK_EQ(count(madt(records)), 2);
  CHECK_EQ(count(srat(records)), 2);
  CHECK_EQ(count(sealed("HPET", 8, records)), 0); // where would they begin?
  CHECK_EQ(count({}), 0);
  CHECK_EQ(count(sealed("APIC", 0, {})), 0); // ends before its records
  for (const std::uint8_t length : {std::uint8_t{0}, std::uint8_t{1}, std::uint8_t{13}}) {
    bytes wrong = madt(records);
    set(wrong, 44 + 8 + 1, length);
    CHECK_EQ(count(wrong), 1);
  }
  bytes cut = madt(records);
  add(cut, std::uint8_t{7}); // a type, and no length
  CHECK_EQ(count(cut), 2);

  // From an offset, for a table that only the caller knows.
  const bytes other = sealed("XYZT", 3, records);
  const auto all = acpi::entries(other, 39);
  CHECK_EQ(std::ranges::distance(all.begin(), all.end()), 2);
  CHECK(acpi::entries(other, 4000).begin() == std::default_sentinel);
}

TEST_CASE("acpi: the SRAT's memory in use, with its node") {
  const auto text = [](const bytes& table) {
    const computer pc({table});
    std::string all;
    for (const acpi::memory_piece piece : read(pc).memory_nodes())
      all += std::to_string(piece.node) + ":" + std::to_string(piece.address) + "+" +
             std::to_string(piece.size) + (piece.hot_plug ? "h" : "") +
             (piece.persistent ? "p" : "") + ' ';
    return all;
  };
  bytes records;
  bank(records, 0, 0, 100, 1);
  near(records, 3, 0, 1);       // no memory
  bank(records, 1, 300, 50, 0); // not in use
  bank(records, 0x201, 1000, 50, 1);
  bank(records, 1, 2000, 0, 1); // nothing
  bank(records, 1, 3000, 10, 3);
  bank(records, 1, 4000, 10, 5);
  bank(records, 1, ~std::uint64_t{0} - 9, 10, 1); // up to the last address
  bank(records, 1, ~std::uint64_t{0} - 9, 11, 1); // and past it
  CHECK_EQ(text(srat(records)),
           "0:0+100 513:1000+50 1:3000+10h 1:4000+10p 1:18446744073709551606+10 ");
  // Before revision 2 a node is one byte.
  CHECK_EQ(text(srat(records, 1)),
           "0:0+100 1:1000+50 1:3000+10h 1:4000+10p 1:18446744073709551606+10 ");
  bytes brief;
  bank(brief, 1, 0, 100, 1);
  brief.resize(39);
  set(brief, 1, std::uint8_t{39});
  CHECK_EQ(text(srat(brief)), "");
  bytes other;
  bank(other, 1, 0, 100, 1);
  set(other, 0, std::uint8_t{3}); // as long, and another type
  CHECK_EQ(text(srat(other)), "");
  CHECK_EQ(text(sealed("HPET", 20, records)), ""); // no SRAT
}

TEST_CASE("acpi: the SRAT's processors in use, with their node") {
  const auto text = [](const bytes& table) {
    const computer pc({table});
    std::string all;
    for (const acpi::processor cpu : read(pc).processor_nodes())
      all += std::to_string(cpu.id) + "@" + std::to_string(cpu.node) + ' ';
    return all;
  };
  bytes records;
  near(records, 7, 0x302, 1);
  bank(records, 1, 0, 100, 1);
  near(records, 8, 1, 0); // not in use
  near_x2(records, 300, 0x405, 1);
  near_x2(records, 301, 1, 0);
  near(records, 9, 1, 1);
  CHECK_EQ(text(srat(records)), "7@770 300@1029 9@1 ");
  CHECK_EQ(text(srat(records, 1)), "7@2 300@1029 9@1 ");
}

TEST_CASE("acpi: a legacy interrupt arrives where the overrides say") {
  const auto at = [](const bytes& records, unsigned irq) {
    const computer pc({madt(records)});
    return text(read(pc).interrupt_input(irq));
  };
  bytes records;
  io_apic(records, 100, 0);
  CHECK_EQ(at(records, 4), "100/4 edge high"); // no word about it
  CHECK_EQ(at(records, 15), "100/15 edge high");
  CHECK_EQ(at(records, 16), "none"); // no legacy interrupt
  moved(records, 0, 2, 0);
  moved(records, 9, 9, 0xd);
  moved(records, 5, 5, 0xf);
  moved(records, 10, 11, 0x5);
  moved(records, 10, 12, 0xf);  // a second word about it
  moved(records, 6, 7, 0xf, 1); // of another bus
  moved(records, 12, 12, 0x2);  // reserved polarity
  moved(records, 13, 13, 0x8);  // reserved trigger
  CHECK_EQ(at(records, 0), "100/2 edge high");
  CHECK_EQ(at(records, 2), "none"); // the timer has its input
  CHECK_EQ(at(records, 9), "100/9 level high");
  CHECK_EQ(at(records, 5), "100/5 level low");
  CHECK_EQ(at(records, 10), "100/11 edge high");
  CHECK_EQ(at(records, 6), "100/6 edge high");
  CHECK_EQ(at(records, 12), "none");
  CHECK_EQ(at(records, 13), "none");
  CHECK_EQ(at({}, 4), "none"); // no I/O APIC
}

TEST_CASE("acpi: of several I/O APICs, the one whose inputs reach an interrupt") {
  const auto at = [](const bytes& records, unsigned irq) {
    const computer pc({madt(records)});
    return text(read(pc).interrupt_input(irq));
  };
  bytes records;
  io_apic(records, 300, 48);
  io_apic(records, 200, 24);
  io_apic(records, 0, 30); // no registers
  moved(records, 1, 30, 0);
  moved(records, 3, 48, 0);
  moved(records, 4, 48 + 239, 0);
  moved(records, 5, 48 + 240, 0);
  CHECK_EQ(at(records, 1), "200/6 edge high");
  CHECK_EQ(at(records, 3), "300/0 edge high");
  CHECK_EQ(at(records, 4), "300/239 edge high");
  CHECK_EQ(at(records, 5), "none"); // more than an I/O APIC has
  CHECK_EQ(at(records, 7), "none"); // below the first input of each
  io_apic(records, 100, 0);
  CHECK_EQ(at(records, 7), "100/7 edge high");
  CHECK_EQ(at(records, 1), "200/6 edge high"); // still the nearest
  io_apic(records, 400, 28);
  CHECK_EQ(at(records, 1), "400/2 edge high"); // nearer, and behind it in the table
}

TEST_CASE("acpi: the processors to start, and whether that is all of them") {
  const auto ask = [](const std::vector<bytes>& tables, std::size_t room) {
    const computer pc(tables);
    std::vector<std::uint32_t> ids(room);
    const auto found = read(pc);
    const auto [listed, complete] = found.list_processors(ids, 1);
    std::string all;
    for (const std::uint32_t id : listed)
      all += std::to_string(id) + ' ';
    std::vector<std::uint32_t> same(room); // the older call gives the same ones
    same.resize(found.processor_ids(same, 1));
    CHECK(std::ranges::equal(same, listed));
    return all + (complete ? "all" : "more");
  };
  bytes records;
  local_apic(records, 0, 1);
  local_apic(records, 1, 1); // the one that runs
  io_apic(records, 100, 0);
  local_apic(records, 5, 2); // could be plugged in
  add(records, std::uint32_t{0x0000'1009});
  for (const std::uint32_t word : {300u, 1u, 0u})
    add(records, word);
  local_apic(records, 0, 1); // again
  CHECK_EQ(ask({madt(records)}, 8), "1 0 300 all");
  CHECK_EQ(ask({madt(records)}, 3), "1 0 300 all"); // it just fits
  CHECK_EQ(ask({madt(records)}, 2), "1 0 more");
  CHECK_EQ(ask({madt(records)}, 0), "more");
  CHECK_EQ(ask({}, 8), "1 more"); // no table says so
  bytes cut = records;
  add(cut, std::uint16_t{0}); // a record of no length
  CHECK_EQ(ask({madt(cut)}, 8), "1 0 300 more");
}

TEST_CASE("acpi: the search finds a whole root pointer on a multiple of 16") {
  const computer pc({sealed("FACP", 8, {})});
  const std::span all(pc.memory);
  CHECK(acpi::search(all, 0) == 0x20u);
  CHECK(acpi::search(all, 0xe'0000) == 0xe'0020u);
  CHECK(!acpi::search(all, 0xe'0008));                        // not on such an address
  CHECK(acpi::search(all.subspan(8), 0xe'0008) == 0xe'0020u); // counted from address 0
  CHECK(acpi::search(all.first(0x20 + 36), 0) == 0x20u);
  CHECK(!acpi::search(all.first(0x20 + 35), 0)); // cut off
  CHECK(!acpi::search({}, 0xe'0000));

  computer wrong = pc;
  wrong.memory[0x20 + 9] ^= std::byte{1};
  CHECK(!acpi::search(wrong.memory, 0));
  wrong = pc;
  wrong.memory[0x20 + 33] ^= std::byte{1}; // in the part that the second checksum covers
  CHECK(!acpi::search(wrong.memory, 0));
  // Behind a damaged one there is a good one.
  std::memcpy(&wrong.memory[0x60], &pc.memory[0x20], 36);
  CHECK(acpi::search(wrong.memory, 0) == 0x60u);

  // An old one has 20 bytes and one checksum.
  computer old({sealed("FACP", 8, {})}, true);
  CHECK(acpi::search(std::span(old.memory).first(0x20 + 20), 0) == 0x20u);
  CHECK(!acpi::search(std::span(old.memory).first(0x20 + 19), 0));
  old.memory[0x20 + 9] ^= std::byte{1};
  CHECK(!acpi::search(old.memory, 0));
}
