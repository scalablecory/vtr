// HPACK (RFC 7541): the Appendix C examples byte for byte, the dynamic table's eviction
// and compaction, size updates, the decoder's limits, and the hpack-test-case corpus
// (decoded, then re-encoded and decoded again). Integers and Huffman are field-coding's
// (field_coding_test).
#include <vtr/http2/hpack.hpp>
#include <vtr/testing/testing.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

using namespace vtr::http2;
using vtr::http::field;

namespace {

std::vector<std::byte> unhex(std::string_view h) {
  std::vector<std::byte> out;
  auto nib = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
  for (std::size_t i = 0; i + 1 < h.size(); i += 2)
    out.push_back(static_cast<std::byte>(nib(h[i]) * 16 + nib(h[i + 1])));
  return out;
}
std::string hex(std::span<const std::byte> b) {
  static const char* d = "0123456789abcdef";
  std::string s;
  for (auto x : b) {
    s += d[static_cast<unsigned>(x) >> 4];
    s += d[static_cast<unsigned>(x) & 15];
  }
  return s;
}

// A table with its storage.
template <std::uint32_t Cap>
struct table_with_storage {
  explicit table_with_storage(std::uint32_t max = Cap) : t(bytes, slots, max) {}
  char bytes[Cap];
  hpack::dynamic_table::slot slots[Cap / 32 + 1];
  hpack::dynamic_table t;
};

// A decoder with its table and output.
template <std::uint32_t Cap = 4096>
struct dec {
  explicit dec(std::uint32_t max = Cap, std::uint32_t list = 1 << 16)
      : tab(max), d(tab.t, max), out{std::span<char>(bytes), fields, list} {}
  table_with_storage<Cap> tab;
  hpack::decoder d;
  char bytes[(1 << 16) + Cap];
  field fields[512];
  hpack::decode_output out;
  std::expected<hpack::decoded, hpack::error> run(std::span<const std::byte> b) {
    return d.decode(b, out);
  }
  std::vector<std::string> list(const hpack::decoded& r) const {
    std::vector<std::string> v;
    for (std::size_t i = 0; i < r.count; ++i)
      v.push_back(std::string(fields[i].name) + ": " + std::string(fields[i].value));
    return v;
  }
};

struct example {
  std::string_view hex;
  std::vector<std::string> fields;
  std::uint32_t table_size;
};

// RFC 7541 C.3 (C.4 with Huffman): three requests on one connection.
const std::vector<std::string> req1 = {":method: GET", ":scheme: http", ":path: /",
                                       ":authority: www.example.com"};
std::vector<std::string> plus(std::vector<std::string> v, std::string s) {
  v.push_back(std::move(s));
  return v;
}
const std::vector<std::string> req3 = {":method: GET", ":scheme: https", ":path: /index.html",
                                       ":authority: www.example.com", "custom-key: custom-value"};
const std::vector<std::string> resp12 = {":status: 302", "cache-control: private",
                                         "date: Mon, 21 Oct 2013 20:13:21 GMT",
                                         "location: https://www.example.com"};
std::vector<std::string> resp2() {
  auto v = resp12;
  v[0] = ":status: 307";
  return v;
}
const std::vector<std::string> resp3 = {
    ":status: 200",
    "cache-control: private",
    "date: Mon, 21 Oct 2013 20:13:22 GMT",
    "location: https://www.example.com",
    "content-encoding: gzip",
    "set-cookie: foo=ASDJKHQKBZXOQWEOPIUAXQWEOIU; max-age=3600; version=1"};

const std::vector<example> c3 = {
    {"828684410f7777772e6578616d706c652e636f6d", req1, 57},
    {"828684be58086e6f2d6361636865", plus(req1, "cache-control: no-cache"), 110},
    {"828785bf400a637573746f6d2d6b65790c637573746f6d2d76616c7565", req3, 164}};
const std::vector<example> c4 = {
    {"828684418cf1e3c2e5f23a6ba0ab90f4ff", req1, 57},
    {"828684be5886a8eb10649cbf", plus(req1, "cache-control: no-cache"), 110},
    {"828785bf408825a849e95ba97d7f8925a849e95bb8e8b4bf", req3, 164}};
const std::vector<example> c5 = {
    {"4803333032580770726976617465611d4d6f6e2c203231204f637420323031332032303a31333a32312047"
     "4d546e1768747470733a2f2f7777772e6578616d706c652e636f6d",
     resp12, 222},
    {"4803333037c1c0bf", resp2(), 222},
    {"88c1611d4d6f6e2c203231204f637420323031332032303a31333a323220474d54c05a04677a6970773866"
     "6f6f3d4153444a4b48514b425a584f5157454f50495541585157454f49553b206d61782d6167653d33363030"
     "3b2076657273696f6e3d31",
     resp3, 215}};
const std::vector<example> c6 = {
    {"488264025885aec3771a4b6196d07abe941054d444a8200595040b8166e082a62d1bff6e919d29ad171863c7"
     "8f0b97c8e9ae82ae43d3",
     resp12, 222},
    {"4883640effc1c0bf", resp2(), 222},
    {"88c16196d07abe941054d444a8200595040b8166e084a62d1bffc05a839bd9ab77ad94e7821dd7f2e6c7b33"
     "5dfdfcd5b3960d5af27087f3672c1ab270fb5291f9587316065c003ed4ee5b1063d5007",
     resp3, 215}};

void check_decodes(const std::vector<example>& ex, std::uint32_t table) {
  dec<4096> d(table);
  for (const auto& e : ex) {
    auto b = unhex(e.hex);
    auto r = d.run(b);
    REQUIRE(r.has_value());
    CHECK(!r->overflow);
    CHECK(d.list(*r) == e.fields);
    CHECK_EQ(d.tab.t.size(), e.table_size);
  }
}

void check_encodes(const std::vector<example>& ex, std::uint32_t table, bool huffman) {
  table_with_storage<4096> tab(table);
  hpack::encoder enc(&tab.t, table); // the decoder's SETTINGS value is `table`
  enc.set_huffman(huffman);
  for (const auto& e : ex) {
    std::byte out[512];
    std::size_t n = enc.begin_block(out);
    for (const auto& f : e.fields) {
      const auto colon = f.find(": ", 1);
      n += enc.encode(out + n, std::string_view(f).substr(0, colon),
                      std::string_view(f).substr(colon + 2));
    }
    CHECK_EQ(hex({out, n}), std::string(e.hex));
    CHECK_EQ(tab.t.size(), e.table_size);
  }
}

} // namespace

TEST_CASE("hpack RFC 7541 C.2: single literal and indexed representations") {
  {
    dec<4096> d;
    auto r = d.run(unhex("400a637573746f6d2d6b65790d637573746f6d2d686561646572"));
    REQUIRE(r.has_value());
    CHECK(d.list(*r) == std::vector<std::string>{"custom-key: custom-header"});
    CHECK_EQ(d.tab.t.size(), 55u);
  }
  {
    dec<4096> d;
    auto r = d.run(unhex("040c2f73616d706c652f70617468"));
    REQUIRE(r.has_value());
    CHECK(d.list(*r) == std::vector<std::string>{":path: /sample/path"});
    CHECK_EQ(d.tab.t.count(), 0u);
  }
  {
    dec<4096> d;
    auto r = d.run(unhex("100870617373776f726406736563726574"));
    REQUIRE(r.has_value());
    CHECK(d.list(*r) == std::vector<std::string>{"password: secret"});
    CHECK_EQ(d.tab.t.count(), 0u);
  }
  {
    dec<4096> d;
    auto r = d.run(unhex("82"));
    REQUIRE(r.has_value());
    CHECK(d.list(*r) == std::vector<std::string>{":method: GET"});
  }
  // The encoder's forms, byte for byte.
  std::byte out[64];
  hpack::encoder e; // no dynamic table: incremental is sent without indexing
  e.set_huffman(false);
  std::size_t n = e.encode(out, ":path", "/sample/path", hpack::indexing::without);
  CHECK_EQ(hex({out, n}), std::string("040c2f73616d706c652f70617468"));
  n = e.encode(out, "password", "secret", hpack::indexing::never);
  CHECK_EQ(hex({out, n}), std::string("100870617373776f726406736563726574"));
  n = e.encode(out, ":method", "GET");
  CHECK_EQ(hex({out, n}), std::string("82"));
  table_with_storage<4096> tab;
  hpack::encoder ei(&tab.t);
  ei.set_huffman(false);
  n = ei.encode(out, "custom-key", "custom-header");
  CHECK_EQ(hex({out, n}), std::string("400a637573746f6d2d6b65790d637573746f6d2d686561646572"));
  CHECK_EQ(tab.t.size(), 55u);
}

TEST_CASE("hpack RFC 7541 C.3 to C.6: requests and responses decoded and encoded exactly") {
  check_decodes(c3, 4096);
  check_decodes(c4, 4096);
  check_decodes(c5, 256);
  check_decodes(c6, 256);
  check_encodes(c3, 4096, false);
  check_encodes(c4, 4096, true);
  check_encodes(c5, 256, false);
  check_encodes(c6, 256, true);
}

TEST_CASE("hpack static table: a lookup finds the first entries that a walk over the table does") {
  std::vector<std::string> names{"", "x", std::string(33, 'a'), std::string(300, 'a')};
  std::vector<std::string> values{"no such value"};
  for (const hpack::static_entry& e : hpack::static_table) {
    std::string upper(e.name), other(e.name);
    for (char& c : upper)
      c = c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c;
    other.back() = '_';
    names.insert(names.end(), {std::string(e.name), upper, other, std::string(e.name) + "x"});
    values.emplace_back(e.value);
  }
  std::size_t full = 0, by_name = 0, neither = 0;
  for (const std::string& name : names)
    for (const std::string& value : values) {
      hpack::table_match want; // by looking at every entry
      for (std::uint32_t i = hpack::static_count; i-- > 0;)
        if (vtr::field_coding::equal_lower(hpack::static_table[i].name, name)) {
          want.name = i + 1;
          want.full = hpack::static_table[i].value == value ? i + 1 : want.full;
        }
      const hpack::table_match found = hpack::find_static(name, value);
      if (found.full != want.full || found.name != want.name)
        CHECK_EQ(name + ": " + value, "");
      full += found.full != 0;
      by_name += found.full == 0 && found.name != 0;
      neither += found.name == 0;
    }
  CHECK(full >= 2 * hpack::static_count);
  CHECK(by_name > 1000u);
  CHECK(neither > 1000u);
}

TEST_CASE("hpack names are lowercased by the encoder and compared lowercased") {
  table_with_storage<4096> tab;
  hpack::encoder e(&tab.t);
  std::byte out[64];
  std::size_t n = e.encode(out, "Content-Type", "text/plain");
  dec<4096> d;
  auto r = d.run({out, n});
  REQUIRE(r.has_value());
  CHECK(d.list(*r) == std::vector<std::string>{"content-type: text/plain"});
  // Second time: indexed from the dynamic table (one octet), whatever the case.
  n = e.encode(out, "CONTENT-TYPE", "text/plain");
  CHECK_EQ(n, 1u);
  CHECK_EQ(hex({out, n}), std::string("be"));
}

TEST_CASE("hpack dynamic table: eviction, compaction across the end, oversized entries") {
  table_with_storage<256> tab(256);
  auto& t = tab.t;
  // 40 entries of 32 + 10 + 10 = 52 octets: at most 4 live at once, the byte region
  // compacted many times.
  for (int i = 0; i < 40; ++i) {
    std::string n = "name-" + std::to_string(1000 + i).substr(0, 4) + "x";
    std::string v = "value" + std::to_string(10000 + i);
    t.insert(n.substr(0, 10), v.substr(0, 10));
    REQUIRE(t.size() <= 256u);
    CHECK_EQ(t.get(0).value, std::string_view(v).substr(0, 10));
  }
  CHECK_EQ(t.count(), 4u);
  CHECK_EQ(t.size(), 208u);
  CHECK_EQ(t.get(3).value, std::string_view("value10036"));
  // An entry larger than the maximum empties the table (RFC 7541 4.4).
  t.insert(std::string(200, 'n'), std::string(40, 'v'));
  CHECK_EQ(t.count(), 0u);
  CHECK_EQ(t.size(), 0u);
  // Exactly the maximum fits alone.
  t.insert("a", std::string(256 - 33, 'v'));
  CHECK_EQ(t.count(), 1u);
  CHECK_EQ(t.size(), 256u);
  t.set_max_size(100);
  CHECK_EQ(t.count(), 0u);
  t.set_max_size(100000); // capped at the storage
  CHECK_EQ(t.max_size(), 256u);
}

namespace {
// A heap that counts what it lends and refuses every take after `allow` of them.
struct counted_heap {
  std::size_t allow = static_cast<std::size_t>(-1), takes = 0, live = 0, refused = 0;
  vtr::alloc::page_supply memory;
  counted_heap() {
    memory.ctx = this;
    memory.take = [](void* ctx, std::size_t bytes, std::size_t align) noexcept -> void* {
      auto* h = static_cast<counted_heap*>(ctx);
      if (h->takes == h->allow) {
        ++h->refused;
        return nullptr;
      }
      ++h->takes;
      h->live += bytes;
      return vtr::alloc::default_take(nullptr, bytes, align);
    };
    memory.give = [](void* ctx, void* p, std::size_t bytes, std::size_t align) noexcept {
      static_cast<counted_heap*>(ctx)->live -= bytes;
      vtr::alloc::default_give(nullptr, p, bytes, align);
    };
  }
};
} // namespace

TEST_CASE("hpack dynamic table: a growing table takes storage as entries need it, up to what "
          "its maximum uses, and gives it back") {
  counted_heap heap;
  {
    hpack::dynamic_table t(&heap.memory, 65536, 65536);
    CHECK_EQ(t.held(), 0u); // nothing before the first entry
    REQUIRE(t.insert("a", "1"));
    const std::size_t first = t.held();
    CHECK(first > 0u);
    CHECK(first < 1024u); // a small first block, not the maximum
    // 60 entries of 1000 octets: past 4096, near the maximum, each still there.
    for (int i = 0; i < 60; ++i)
      REQUIRE(t.insert("x-" + std::to_string(100 + i),
                       std::string(995, static_cast<char>('a' + i % 26))));
    CHECK_EQ(t.count(), 61u);
    CHECK(t.size() > 4096u);
    CHECK_EQ(t.get(59).value.size(), 995u);
    CHECK_EQ(t.get(59).name, std::string_view("x-100"));
    CHECK_EQ(t.get(60).name, std::string_view("a"));
    CHECK(t.held() <= 65536u + (65536u / 32) * sizeof(hpack::dynamic_table::slot));
    // Many empty entries need slots, not bytes: the slots grow alone.
    t.set_max_size(32 * 300);
    for (int i = 0; i < 300; ++i)
      REQUIRE(t.insert("", ""));
    CHECK_EQ(t.count(), 300u);
    CHECK(heap.live > 0u);
  }
  CHECK_EQ(heap.live, 0u); // every block back
  {
    // A maximum between two doublings: filled, the table holds no more than it can use.
    constexpr std::uint32_t most = 5000;
    hpack::dynamic_table t(&heap.memory, most, most);
    for (int i = 0; i < 10; ++i)
      REQUIRE(t.insert("x-" + std::to_string(100 + i), std::string(460, 'v')));
    REQUIRE(t.size() > 4096u); // past the doubling under the maximum
    CHECK(t.held() <= most + (most / 32) * sizeof(hpack::dynamic_table::slot));
  }
  CHECK_EQ(heap.live, 0u);
}

TEST_CASE("hpack dynamic table: a growing table refused its storage says so") {
  counted_heap heap;
  heap.allow = 2; // the first bytes and slots
  hpack::dynamic_table t(&heap.memory, 8192, 8192);
  REQUIRE(t.insert("a", std::string(100, 'v')));
  CHECK(!t.insert("b", std::string(4000, 'v'))); // its bytes would need a larger block
  CHECK_EQ(heap.refused, 1u);
}

TEST_CASE("hpack decoder: an entry the output has no room for is inserted from a heap block, the "
          "table in step; a refused block is no_memory") {
  for (const bool refuse : {false, true}) {
    counted_heap heap;
    hpack::dynamic_table t(&heap.memory, 4096, 4096);
    hpack::decoder d(t, 4096);
    char bytes[64];
    field fields[8];
    const hpack::decode_output small{bytes, fields, 1 << 16};
    // A literal with incremental indexing, name "n", a value of 1000 octets: past `bytes`.
    std::vector<std::byte> b = unhex("4001");
    b.push_back(std::byte{'n'});
    std::byte len[4];
    const std::size_t k = vtr::field_coding::encode_integer(len, 1000u, 7, 0);
    b.insert(b.end(), len, len + k);
    b.insert(b.end(), 1000, std::byte{'v'});
    REQUIRE(b.size() > sizeof bytes);
    if (refuse)
      heap.allow = 0; // the decoder's block for the entry, the first take
    auto r = d.decode(b, small);
    if (refuse) {
      REQUIRE(!r);
      CHECK(r.error() == hpack::error::no_memory);
      continue;
    }
    REQUIRE(r.has_value());
    CHECK(r->overflow); // the field itself was not kept
    REQUIRE(t.count() == 1u);
    CHECK_EQ(t.get(0).value, std::string_view(std::string(1000, 'v')));
    // The next block refers to it.
    static char roomy[2048];
    r = d.decode(unhex("be"), {roomy, fields, 1 << 16});
    REQUIRE(r.has_value());
    CHECK_EQ(fields[0].value.size(), 1000u);
    CHECK_EQ(heap.live, t.held()); // the decoder's block went back
  }
}

namespace {
// A growing table whose one entry has neither name nor value, so that it holds no octets, only a
// slot: UBSan refuses a copy from its null pointer, of no octets too.
struct empty_entry {
  empty_entry() {
    const auto first = reads.decode(unhex("400000"), {bytes, fields, 1 << 16});
    REQUIRE(first.has_value());
    REQUIRE(table.count() == 1u);
    REQUIRE(table.get(0).name.data() == nullptr);
  }
  counted_heap heap;
  hpack::dynamic_table table{&heap.memory, 4096, 4096};
  hpack::decoder reads{table, 4096};
  char bytes[64];
  field fields[8];
};
} // namespace

TEST_CASE("hpack decoder: an entry of a growing table that holds no octets is read by its index") {
  empty_entry of;
  const auto r = of.reads.decode(unhex("be"), {of.bytes, of.fields, 1 << 16});
  REQUIRE(r.has_value());
  REQUIRE(r->count == 1u);
  CHECK(of.fields[0].name.empty());
  CHECK(of.fields[0].value.empty());
}

TEST_CASE("hpack decoder: the name of an entry that holds no octets serves for a new entry") {
  empty_entry of;
  const auto r = of.reads.decode(unhex("7e0176"), {of.bytes, of.fields, 1 << 16});
  REQUIRE(r.has_value());
  REQUIRE(r->count == 1u);
  CHECK(of.fields[0].name.empty());
  CHECK_EQ(of.fields[0].value, std::string_view("v"));
  REQUIRE(of.table.count() == 2u);
  CHECK_EQ(of.table.get(0).value, std::string_view("v"));
}

TEST_CASE("hpack decoder: the name of an entry that holds no octets serves for a new entry whose "
          "value the output has no room for") {
  empty_entry of;
  const auto r = of.reads.decode(unhex("7e027677"), {std::span(of.bytes, 1), of.fields, 1 << 16});
  REQUIRE(r.has_value());
  CHECK(r->overflow); // so the entry went by a heap block
  REQUIRE(of.table.count() == 2u);
  CHECK(of.table.get(0).name.empty());
  CHECK_EQ(of.table.get(0).value, std::string_view("vw"));
}

TEST_CASE("hpack decoder: a new entry may name the entry its insertion evicts (4.4)") {
  dec<4096> d(64);
  // custom-key: custom-header (55 octets) fills a 64-octet table; then a literal with
  // incremental indexing whose name is index 62 (that entry) and value "x": inserting it
  // evicts its own name's entry.
  auto r = d.run(unhex("400a637573746f6d2d6b65790d637573746f6d2d686561646572"
                       "7e0178"));
  REQUIRE(r.has_value());
  CHECK(d.list(*r) == (std::vector<std::string>{"custom-key: custom-header", "custom-key: x"}));
  CHECK_EQ(d.tab.t.count(), 1u);
  CHECK_EQ(d.tab.t.get(0).name, std::string_view("custom-key"));
}

TEST_CASE("hpack decoder: size updates only first, within the limit, and when required") {
  {
    dec<4096> d;
    CHECK(d.run(unhex("823f")).error() == hpack::error::size_update); // after a field
  }
  {
    dec<4096> d(4096);
    CHECK(d.run(unhex("3fe21f")).error() == hpack::error::size_update); // 4097 > 4096
    auto r = d.run(unhex("3fe11f82"));                                  // 4096
    REQUIRE(r.has_value());
    CHECK_EQ(r->count, 1u);
  }
  {
    dec<4096> d(4096);
    // Ours lowered to 100: the next block must start with an update to at most 100.
    d.d.set_settings_max(100);
    CHECK(d.run(unhex("82")).error() == hpack::error::size_update);
    CHECK(d.run(unhex("")).error() == hpack::error::size_update);
    CHECK(d.run(unhex("3f4682")).error() == hpack::error::size_update); // 31 + 70 = 101 > 100
    auto r = d.run(unhex("3f0682"));                                    // 31 + 6 = 37
    REQUIRE(r.has_value());
    CHECK_EQ(d.tab.t.max_size(), 37u);
    r = d.run(unhex("82")); // no longer required
    REQUIRE(r.has_value());
    // Two updates in a row (lowered, then raised) are allowed.
    r = d.run(unhex("203f4582"));
    REQUIRE(r.has_value());
    CHECK_EQ(d.tab.t.max_size(), 100u);
  }
  {
    // The encoder announces a lowered then raised maximum as two updates, lowest first.
    table_with_storage<4096> tab;
    hpack::encoder e(&tab.t);
    std::byte out[16];
    CHECK_EQ(e.begin_block(out), 0u);
    e.set_peer_max(0);
    e.set_peer_max(8192); // capped at the storage, 4096
    const std::size_t n = e.begin_block(out);
    CHECK_EQ(hex({out, n}), std::string("203fe11f"));
    CHECK_EQ(e.begin_block(out), 0u);
    // A table of another size than 4096 announces itself first.
    table_with_storage<256> small(256);
    hpack::encoder e2(&small.t);
    CHECK_EQ(hex({out, e2.begin_block(out)}), std::string("3fe101"));
  }
}

TEST_CASE("hpack decoder: bad indices, truncation and Huffman errors are errors") {
  dec<4096> d;
  CHECK(d.run(unhex("80")).error() == hpack::error::bad_index);     // index 0
  CHECK(d.run(unhex("be")).error() == hpack::error::bad_index);     // 62, empty table
  CHECK(d.run(unhex("7e0178")).error() == hpack::error::bad_index); // name 62
  CHECK(d.run(unhex("400a6375")).error() == hpack::error::truncated);
  CHECK(d.run(unhex("0082")).error() == hpack::error::truncated); // value missing
  CHECK(d.run(unhex("4081ff0161")).error() == hpack::error::huffman);
  CHECK(d.run(unhex("ff")).error() == hpack::error::truncated);
  // An empty block decodes to nothing.
  auto r = d.run({});
  REQUIRE(r.has_value());
  CHECK_EQ(r->count, 0u);
}

TEST_CASE("hpack decoder: an HPACK bomb is counted, not stored, and the table stays in step") {
  // One 4000-octet entry, then 2000 one-octet references to it: 8 MB of list from 6 KB.
  std::vector<std::byte> b;
  std::byte head[8];
  std::size_t n = vtr::field_coding::encode_integer(head, 0u, 6, 0x40);
  b.insert(b.end(), head, head + n);
  n = vtr::field_coding::encode_integer(head, 1u, 7, 0);
  b.insert(b.end(), head, head + n);
  b.push_back(std::byte{'b'});
  n = vtr::field_coding::encode_integer(head, 4000u, 7, 0);
  b.insert(b.end(), head, head + n);
  b.insert(b.end(), 4000, std::byte{'x'});
  for (int i = 0; i < 2000; ++i)
    b.push_back(std::byte{0xbe});
  b.push_back(std::byte{0x82}); // and a static field after
  dec<4096> d(4096, 16384);
  auto r = d.run(b);
  REQUIRE(r.has_value());
  CHECK(r->overflow);
  CHECK(r->count <= 4u); // what fit in 16 KiB of list
  CHECK_EQ(r->list_size, 2001ull * (4001 + 32) + (7 + 3 + 32));
  CHECK_EQ(d.tab.t.count(), 1u);
  // The next block still refers to the entry correctly.
  r = d.run(unhex("be"));
  REQUIRE(r.has_value());
  CHECK(!r->overflow);
  CHECK_EQ(d.fields[0].value.size(), 4000u);
  // Fields over the array's count are dropped too.
  dec<4096> few(4096);
  few.out.fields = std::span<field>(few.fields, 2);
  r = few.run(unhex("828684"));
  REQUIRE(r.has_value());
  CHECK(r->overflow);
  CHECK_EQ(r->count, 2u);
}

// --- the hpack-test-case corpus -----------------------------------------------------------

namespace {

// Just enough JSON for the corpus: objects, arrays, strings (with \uXXXX of ASCII and
// the usual escapes), numbers.
struct json {
  enum kind_t { null, number, string, array, object } kind = null;
  double num = 0;
  std::string str;
  std::vector<json> items;
  // An object's keys and values (a pair of an incomplete type would not compile).
  std::vector<std::string> keys;
  std::vector<json> values;
  const json* get(std::string_view k) const {
    for (std::size_t i = 0; i < keys.size(); ++i)
      if (keys[i] == k)
        return &values[i];
    return nullptr;
  }
};

struct json_parser {
  std::string_view s;
  std::size_t i = 0;
  void ws() {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\n' || s[i] == '\r' || s[i] == '\t'))
      ++i;
  }
  bool failed = false;
  [[nodiscard]] char at() const { return i < s.size() ? s[i] : '\0'; }
  std::string str() {
    std::string out;
    ++i; // "
    while (at() != '"' && i < s.size()) {
      if (s[i] == '\\') {
        ++i;
        char c = at();
        ++i;
        if (c == 'u') {
          unsigned v = 0;
          for (int k = 0; k < 4; ++k) {
            const char h = at();
            ++i;
            v = v * 16 + static_cast<unsigned>(h <= '9' ? h - '0' : (h | 0x20) - 'a' + 10);
          }
          if (v < 0x80) {
            out += static_cast<char>(v);
          } else if (v < 0x800) {
            out += static_cast<char>(0xc0 | (v >> 6));
            out += static_cast<char>(0x80 | (v & 0x3f));
          } else {
            out += static_cast<char>(0xe0 | (v >> 12));
            out += static_cast<char>(0x80 | ((v >> 6) & 0x3f));
            out += static_cast<char>(0x80 | (v & 0x3f));
          }
        } else {
          out += c == 'n'   ? '\n'
                 : c == 't' ? '\t'
                 : c == 'r' ? '\r'
                 : c == 'b' ? '\b'
                 : c == 'f' ? '\f'
                            : c;
        }
      } else {
        out += s[i++];
      }
    }
    ++i;
    return out;
  }
  json value() {
    ws();
    json j;
    if (at() == '{') {
      j.kind = json::object;
      ++i;
      ws();
      while (at() != '}' && !failed && i < s.size()) {
        ws();
        std::string k = str();
        ws();
        ++i; // :
        j.keys.push_back(std::move(k));
        j.values.push_back(value());
        ws();
        if (at() == ',')
          ++i;
        ws();
      }
      ++i;
    } else if (at() == '[') {
      j.kind = json::array;
      ++i;
      ws();
      while (at() != ']' && !failed && i < s.size()) {
        j.items.push_back(value());
        ws();
        if (at() == ',')
          ++i;
        ws();
      }
      ++i;
    } else if (at() == '"') {
      j.kind = json::string;
      j.str = str();
    } else if (s.substr(i, 4) == "null") {
      j.kind = json::null; // "header_table_size": null (swift-nio-hpack): no value
      i += 4;
    } else {
      // The corpus has non-negative integers and null only; anything else fails.
      j.kind = json::number;
      std::size_t e = i;
      while (e < s.size() && s[e] >= '0' && s[e] <= '9') {
        j.num = j.num * 10 + (s[e] - '0');
        ++e;
      }
      if (e == i) {
        vtr::testing::write("json: unexpected '");
        vtr::testing::write(s.substr(i, 20));
        vtr::testing::write("'\n");
        failed = true;
        i = s.size();
        return j;
      }
      i = e;
    }
    return j;
  }
};

struct corpus_counts {
  int stories = 0, decoded = 0, encoded = 0;
};

void run_story(const std::filesystem::path& p, corpus_counts& n, bool decode) {
  std::ifstream f(p);
  std::stringstream ss;
  ss << f.rdbuf();
  const std::string text = ss.str();
  json_parser jp{text};
  const json root = jp.value();
  if (jp.failed)
    vtr::testing::write(p.string() + ": not parsed\n");
  REQUIRE(!jp.failed);
  const json* cases = root.get("cases");
  REQUIRE(cases != nullptr);
  ++n.stories;
  // Up to the 16384 octets of nghttp2-16384-4096, starting at the default 4096.
  dec<16384> d(4096);
  // The re-encoding side: our encoder into our decoder, with a dynamic table.
  table_with_storage<4096> etab;
  hpack::encoder enc(&etab.t);
  dec<4096> d2(4096);
  for (const json& c : cases->items) {
    std::vector<std::pair<std::string, std::string>> want;
    for (const json& h : c.get("headers")->items)
      want.emplace_back(h.keys[0], h.values[0].str);
    if (const json* ts = c.get("header_table_size"); ts && ts->kind == json::number) {
      // Acknowledged just before this case: the encoder must announce it.
      d.d.set_settings_max(static_cast<std::uint32_t>(ts->num));
    }
    if (decode) {
      const json* w = c.get("wire");
      REQUIRE(w != nullptr);
      auto b = unhex(w->str);
      auto r = d.run(b);
      if (!r.has_value()) {
        vtr::testing::write(p.string());
        vtr::testing::write(": decode failed\n");
      }
      REQUIRE(r.has_value());
      CHECK(!r->overflow);
      REQUIRE(r->count == want.size());
      for (std::size_t i = 0; i < want.size(); ++i) {
        CHECK(d.fields[i].name == want[i].first);
        CHECK(d.fields[i].value == want[i].second);
      }
      ++n.decoded;
    }
    std::vector<std::byte> out;
    std::size_t bound = hpack::encoder::max_begin_size;
    for (auto& [k, v] : want)
      bound += hpack::encoder::max_field_size(k, v);
    out.resize(bound);
    std::size_t len = enc.begin_block(out.data());
    for (auto& [k, v] : want) {
      // Corpus names are lowercase; HTTP/2 requires it, and the encoder lowercases.
      len += enc.encode(out.data() + len, k, v);
      REQUIRE(len <= bound);
    }
    auto r = d2.run({out.data(), len});
    REQUIRE(r.has_value());
    REQUIRE(r->count == want.size());
    for (std::size_t i = 0; i < want.size(); ++i) {
      CHECK(d2.fields[i].name == want[i].first);
      CHECK(d2.fields[i].value == want[i].second);
    }
    CHECK_EQ(d2.tab.t.size(), etab.t.size());
    ++n.encoded;
  }
}

} // namespace

TEST_CASE("hpack-test-case corpus: every story decodes, and re-encodes to the same lists") {
  namespace fs = std::filesystem;
  const fs::path root = VTR_HPACK_CORPUS;
  REQUIRE(fs::exists(root / "raw-data"));
  corpus_counts n;
  std::vector<fs::path> dirs;
  for (auto& e : fs::directory_iterator(root))
    if (e.is_directory() && e.path().filename() != "util" && e.path().filename() != ".git")
      dirs.push_back(e.path());
  std::sort(dirs.begin(), dirs.end());
  for (auto& dir : dirs) {
    std::vector<fs::path> stories;
    for (auto& e : fs::directory_iterator(dir))
      if (e.path().extension() == ".json")
        stories.push_back(e.path());
    std::sort(stories.begin(), stories.end());
    for (auto& s : stories)
      run_story(s, n, dir.filename() != "raw-data");
  }
  vtr::testing::write("corpus ");
  vtr::testing::write(root.string());
  vtr::testing::write(": stories ");
  vtr::testing::write_int(n.stories);
  vtr::testing::write(", blocks decoded ");
  vtr::testing::write_int(n.decoded);
  vtr::testing::write(", re-encoded ");
  vtr::testing::write_int(n.encoded);
  vtr::testing::write("\n");
  CHECK(n.stories >= 60);
  CHECK(n.decoded > 1000);
}
