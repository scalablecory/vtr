// HPACK (RFC 7541): the static and dynamic tables, and a decoder and an encoder over
// caller storage. Only a growing dynamic table allocates (its storage, from a page
// supply's heap); a decoder may take one block of the heap for an entry its output has no
// room for. Its integers, string literals and Huffman code are `field_coding`'s (decision
// 0125 item 1), which QPACK shares.
//
// The static table was generated from RFC 7541 Appendix A (decision 0048), not typed.
// Everything an encoder needs at compile time (field_coding's integers and Huffman
// encoding, static-table lookup) is constexpr, for prepared field blocks (prepared.hpp);
// decoding is in src/hpack.cpp.
//
// Bounded work: decoding a block is linear in its encoded size. A decoded list larger
// than the caller's limit is still decoded (the dynamic table must stay in step with the
// peer's), but its fields are dropped once they no longer fit, so a block that refers to
// a large table entry many times (an "HPACK bomb") costs one comparison per reference.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>
#include <vtr/arena/arena.hpp>
#include <vtr/field_coding/huffman.hpp>
#include <vtr/field_coding/integer.hpp>
#include <vtr/field_coding/name_index.hpp>
#include <vtr/http/parser.hpp>

namespace vtr::http2::hpack {

// The first three are field_coding::error's, in its order (src/hpack.cpp converts by
// value).
enum class error : std::uint8_t {
  truncated,        // the block ends inside a representation
  integer_overflow, // an integer that does not fit 32 bits (or uses more than 5 octets)
  huffman,          // EOS inside a string, padding over 7 bits or not EOS's leading ones
  bad_index,        // index 0, or past the static and dynamic tables
  size_update,      // a table size update after a field, above the limit, or one missing
  no_memory,        // the heap refused an entry's storage: the table is no longer the peer's
};

// RFC 7541 4.1: an entry's size is its name and value lengths plus 32.
inline constexpr std::uint32_t entry_overhead = 32;

struct static_entry {
  std::string_view name, value;
};

// RFC 7541 Appendix A; index i + 1 is static_table[i].
inline constexpr std::size_t static_count = 61;
inline constexpr static_entry static_table[static_count] = {
    {":authority", ""},
    {":method", "GET"},
    {":method", "POST"},
    {":path", "/"},
    {":path", "/index.html"},
    {":scheme", "http"},
    {":scheme", "https"},
    {":status", "200"},
    {":status", "204"},
    {":status", "206"},
    {":status", "304"},
    {":status", "400"},
    {":status", "404"},
    {":status", "500"},
    {"accept-charset", ""},
    {"accept-encoding", "gzip, deflate"},
    {"accept-language", ""},
    {"accept-ranges", ""},
    {"accept", ""},
    {"access-control-allow-origin", ""},
    {"age", ""},
    {"allow", ""},
    {"authorization", ""},
    {"cache-control", ""},
    {"content-disposition", ""},
    {"content-encoding", ""},
    {"content-language", ""},
    {"content-length", ""},
    {"content-location", ""},
    {"content-range", ""},
    {"content-type", ""},
    {"cookie", ""},
    {"date", ""},
    {"etag", ""},
    {"expect", ""},
    {"expires", ""},
    {"from", ""},
    {"host", ""},
    {"if-match", ""},
    {"if-modified-since", ""},
    {"if-none-match", ""},
    {"if-range", ""},
    {"if-unmodified-since", ""},
    {"last-modified", ""},
    {"link", ""},
    {"location", ""},
    {"max-forwards", ""},
    {"proxy-authenticate", ""},
    {"proxy-authorization", ""},
    {"range", ""},
    {"referer", ""},
    {"refresh", ""},
    {"retry-after", ""},
    {"server", ""},
    {"set-cookie", ""},
    {"strict-transport-security", ""},
    {"transfer-encoding", ""},
    {"user-agent", ""},
    {"vary", ""},
    {"via", ""},
    {"www-authenticate", ""},
};

// --- the static table -------------------------------------------------------------------------

inline constexpr auto static_names =
    field_coding::index_names<field_coding::longest_name(static_table)>(static_table);

// What a table holds of one field.
struct table_match {
  std::uint32_t full = 0; // index of an entry with this name and value (0: none)
  std::uint32_t name = 0; // index of an entry with this name (0: none)
};

// `name` is compared lowercased.
constexpr table_match find_static(std::string_view name, std::string_view value) noexcept {
  table_match m;
  for (const std::uint8_t i : static_names.of(name.size()))
    if (field_coding::equal_lower(static_table[i].name, name)) {
      if (m.name == 0)
        m.name = i + 1u;
      if (static_table[i].value == value)
        return {i + 1u, m.name};
    }
  return m;
}

// --- the dynamic table (2.3.2, 4) -------------------------------------------------------------

// A FIFO of entries: `bytes` holds the names and values contiguously (compacted to the
// front when the end is reached, at most capacity() octets moved), and `slots` one record
// per entry. No maximum size above capacity() is accepted.
//
// Over caller storage, capacity() is bytes.size() and slots must hold capacity() / 32
// records. Growing (the second constructor), the table starts with no storage and takes
// it from `memory`'s heap (`take` and `give`) as entries need it, up to capacity(): bytes
// and slots each double, at most to what the maximum size can use, the live entries
// copied and the old block given back. A refused take leaves the table unusable: insert()
// returns false, and the caller ends what uses it (a decoder's peer cannot be told).
class dynamic_table {
public:
  struct slot {
    std::uint32_t offset, name_size, value_size;
  };
  dynamic_table() noexcept = default;
  dynamic_table(std::span<char> bytes, std::span<slot> slots, std::uint32_t max_size) noexcept
      : bytes_(bytes), slots_(slots), cap_(static_cast<std::uint32_t>(bytes.size())),
        max_(max_size < bytes.size() ? max_size : static_cast<std::uint32_t>(bytes.size())) {}
  // Growing up to `capacity` from `memory` (null: alloc::default_take and default_give),
  // which must outlive the table; the maximum starts at max_size (at most capacity).
  dynamic_table(alloc::page_supply* memory, std::uint32_t capacity, std::uint32_t max_size) noexcept
      : cap_(capacity), max_(max_size < capacity ? max_size : capacity), memory_(memory),
        growing_(true) {}
  dynamic_table(const dynamic_table&) = delete;
  dynamic_table& operator=(const dynamic_table&) = delete;
  ~dynamic_table(); // a growing table gives its blocks back

  [[nodiscard]] std::uint32_t capacity() const noexcept { return cap_; }
  [[nodiscard]] std::uint32_t max_size() const noexcept { return max_; }
  [[nodiscard]] std::uint32_t size() const noexcept { return size_; }
  [[nodiscard]] std::uint32_t count() const noexcept { return count_; }
  // The octets of storage held now (bytes and slots): capacity() over caller storage.
  [[nodiscard]] std::size_t held() const noexcept {
    return bytes_.size() + slots_.size() * sizeof(slot);
  }

  // Entry i (0 is the newest; HPACK index static_count + 1 + i). Views into the storage,
  // valid until the next insert or set_max_size.
  [[nodiscard]] http::field get(std::uint32_t i) const noexcept;
  // Lowers or raises the maximum size (at most capacity()), evicting to fit.
  void set_max_size(std::uint32_t m) noexcept;
  // Adds an entry (the name lowercased when `lowercase`), evicting the oldest to make room;
  // one larger than the maximum empties the table (4.4). Name and value must not point
  // into this table's storage. False when a growing table's memory refused the storage
  // the entry needs: the table is then not the peer's, and is not to be used again.
  bool insert(std::string_view name, std::string_view value, bool lowercase = false) noexcept;
  // Matches against the entries, as for find_static; indices are 1-based within the table.
  [[nodiscard]] table_match find(std::string_view name, std::string_view value) const noexcept;
  // Evicts every entry.
  void clear() noexcept;
  // For decoder only: a block of `bytes` octets from the table's heap (`memory`, else the
  // default heap; nullptr when refused), and its return.
  [[nodiscard]] void* take_block(std::size_t bytes) const noexcept;
  void give_block(void* block, std::size_t bytes) const noexcept;

private:
  void evict_one() noexcept;
  // A growing table's storage for `bytes` octets of live names and values and one more
  // slot than count(): false when the memory refused it.
  bool grow(std::uint32_t bytes) noexcept;
  std::span<char> bytes_;
  std::span<slot> slots_;
  std::uint32_t cap_ = 0, max_ = 0, size_ = 0, count_ = 0;
  std::uint32_t oldest_ = 0;          // slot index of the oldest entry
  std::uint32_t begin_ = 0, end_ = 0; // live bytes
  alloc::page_supply* memory_ = nullptr;
  bool growing_ = false; // bytes_ and slots_ were taken from memory_ (or the default heap)
};

// --- decoder (3, 6) -------------------------------------------------------------------------

struct decode_output {
  // Decoded names and values, the kept fields' from the start; the rest is scratch for the
  // representation being decoded. An entry to insert that does not fit there is decoded
  // again into a block taken from the table's heap (dynamic_table::take_block) for its
  // insertion, and given back.
  std::span<char> bytes;
  std::span<http::field> fields;
  std::uint32_t max_list_size; // sum of name + value + 32 over the fields (RFC 9113 6.5.2)
};

struct decoded {
  std::size_t count = 0;       // fields kept
  std::uint64_t list_size = 0; // of every field in the block, kept or not
  bool overflow = false;       // fields were dropped: the list, bytes or fields limit
  std::size_t bytes = 0;       // octets of out.bytes the kept fields use (from the start)
};

class decoder {
public:
  decoder() noexcept = default;
  // `settings_max`: SETTINGS_HEADER_TABLE_SIZE in effect (4096 until ours is acknowledged).
  decoder(dynamic_table& t, std::uint32_t settings_max) noexcept : t_(&t), limit_(settings_max) {}
  // A new SETTINGS_HEADER_TABLE_SIZE took effect: a lower one must be acknowledged by a
  // size update at the start of the next block (RFC 7541 4.2).
  void set_settings_max(std::uint32_t m) noexcept;
  std::expected<decoded, error> decode(std::span<const std::byte> block,
                                       const decode_output& out) noexcept;
  [[nodiscard]] const dynamic_table& table() const noexcept { return *t_; }

private:
  // The entry at HPACK `index` (static, then dynamic) into `out`, and whether it is
  // static; false for 0 or past both tables.
  bool lookup(std::uint32_t index, http::field& out, bool& out_static) const noexcept;
  // Inserts an entry whose strings did not fit the output: decoded again (the name copied
  // from `indexed`, else decoded from `name`) into a block of the table's heap. False when
  // the heap refused the block or the table its storage.
  bool insert_again(const http::field* indexed, const field_coding::string_ref& name,
                    const field_coding::string_ref& value, std::size_t name_size,
                    std::size_t value_size) noexcept;
  dynamic_table* t_ = nullptr;
  std::uint32_t limit_ = 4096;
  bool update_required_ = false;
};

// --- encoder (6) ------------------------------------------------------------------------

enum class indexing : std::uint8_t {
  incremental, // added to the dynamic table (when the encoder has one)
  without,     // literal without indexing
  never,       // never indexed (6.2.3): for values an intermediary must not compress
};

// Encodes fields with names lowercased (HTTP/2 requires it, RFC 9113 8.2.1). Without a
// dynamic table (the default), `incremental` is sent as `without`.
class encoder {
public:
  encoder() noexcept = default;
  // The table starts at its own maximum; one other than the peer decoder's initial
  // maximum (its SETTINGS_HEADER_TABLE_SIZE, 4096 until it says otherwise) is announced
  // in the first block.
  explicit encoder(dynamic_table* t, std::uint32_t peer_initial = 4096) noexcept : t_(t) {
    if (t_ && t_->max_size() != peer_initial) {
      pending_ = true;
      pending_min_ = t_->max_size();
    }
  }
  // The peer's SETTINGS_HEADER_TABLE_SIZE: the table's maximum becomes the smaller of it
  // and the storage, announced at the start of the next block (6.3).
  void set_peer_max(std::uint32_t m) noexcept;
  // An upper bound of what encode writes for this field, and of begin_block.
  static constexpr std::size_t max_field_size(std::string_view name,
                                              std::string_view value) noexcept {
    return 1 + 5 + 5 + name.size() + 5 + value.size();
  }
  static constexpr std::size_t max_begin_size = 12;
  // Starts a block: writes pending table size updates (at most two) into `out`.
  std::size_t begin_block(std::byte* out) noexcept;
  // Writes one field; `out` must hold max_field_size(name, value).
  std::size_t encode(std::byte* out, std::string_view name, std::string_view value,
                     indexing mode = indexing::incremental) noexcept;
  [[nodiscard]] const dynamic_table* table() const noexcept { return t_; }
  // Huffman-codes strings where shorter (the default); off, every string is raw.
  void set_huffman(bool on) noexcept { huffman_ = on; }

private:
  dynamic_table* t_ = nullptr;
  std::uint32_t pending_min_ = 0xffffffff; // smallest maximum since the last block
  bool pending_ = false;
  bool huffman_ = true;
};

} // namespace vtr::http2::hpack
