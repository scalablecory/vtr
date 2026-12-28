// Argon2id (RFC 9106). Section numbers are that RFC's.
#include <algorithm>
#include <bit>
#include <limits>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/crypto/argon2.hpp>
#include <vtr/crypto/blake2b.hpp>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/detail/declassify.hpp>

namespace vtr::crypto {

namespace {

constexpr std::uint32_t version = 0x13;
constexpr std::uint32_t type_id = 2; // Argon2id
constexpr std::uint32_t slices = 4;  // SL
constexpr std::uint32_t words_in_block = 128;

void put_le32(detail::blake2b_state& hash, std::uint32_t value) noexcept {
  std::byte four[4];
  store_le32(four, value);
  hash.update(four);
}

void put_sized(detail::blake2b_state& hash, input bytes) noexcept {
  put_le32(hash, static_cast<std::uint32_t>(bytes.size()));
  hash.update(bytes.view());
}

// H' (3.3): of `start`, whose length word is already in it, `out.size()` bytes.
void long_hash(const detail::blake2b_state& start, std::span<std::byte> out) noexcept {
  constexpr std::size_t whole = detail::blake2b_state::max_size;
  if (out.size() <= whole) {
    start.finish(out);
    return;
  }
  std::byte link[whole]; // V_i
  start.finish(link);
  while (out.size() > whole) {
    std::copy_n(link, whole / 2, out.begin());
    out = out.subspan(whole / 2);
    detail::blake2b_state next(std::min(out.size(), whole));
    next.update(link);
    next.finish(std::span(link).first(std::min(out.size(), whole)));
  }
  std::copy_n(link, out.size(), out.begin());
  wipe(link);
}

// The state for H' with a result of `size` bytes.
detail::blake2b_state long_hash_of(std::size_t size) noexcept {
  detail::blake2b_state start(std::min(size, detail::blake2b_state::max_size));
  put_le32(start, static_cast<std::uint32_t>(size));
  return start;
}

// GB (3.6).
constexpr void mix(std::uint64_t& a, std::uint64_t& b, std::uint64_t& c,
                   std::uint64_t& d) noexcept {
  const auto add = [](std::uint64_t x, std::uint64_t y) {
    return x + y + 2 * std::uint64_t(std::uint32_t(x)) * std::uint32_t(y);
  };
  a = add(a, b);
  d = std::rotr(d ^ a, 32);
  c = add(c, d);
  b = std::rotr(b ^ c, 24);
  a = add(a, b);
  d = std::rotr(d ^ a, 16);
  c = add(c, d);
  b = std::rotr(b ^ c, 63);
}

// P (3.6) over the 16 words v[first + i * pair] and the one behind each, i from 0 to 7.
template <std::uint32_t Pair>
void permute(std::uint64_t* first) noexcept {
  std::uint64_t v[16];
  for (std::uint32_t i = 0; i < 8; ++i) {
    v[2 * i] = first[i * Pair];
    v[2 * i + 1] = first[i * Pair + 1];
  }
  mix(v[0], v[4], v[8], v[12]);
  mix(v[1], v[5], v[9], v[13]);
  mix(v[2], v[6], v[10], v[14]);
  mix(v[3], v[7], v[11], v[15]);
  mix(v[0], v[5], v[10], v[15]);
  mix(v[1], v[6], v[11], v[12]);
  mix(v[2], v[7], v[8], v[13]);
  mix(v[3], v[4], v[9], v[14]);
  for (std::uint32_t i = 0; i < 8; ++i) {
    first[i * Pair] = v[2 * i];
    first[i * Pair + 1] = v[2 * i + 1];
  }
}

// The blocks behind the RFC's, in the caller's memory too: a small machine's stack is small, and
// they are wiped with the rest.
struct workspace {
  argon2_block& sum;       // R of G
  argon2_block& mixed;     // Q, then Z
  argon2_block& counter;   // what the data-independent places are drawn from
  argon2_block& addresses; // those places
};

// G (3.5) of `work.sum`, which holds R, into `out`: Z XOR R, and XOR what `out` had, `onto`.
void finish_block(const workspace& work, argon2_block& out, bool onto) noexcept {
  std::uint64_t* const r = work.sum.words;
  std::uint64_t* const z = work.mixed.words;
  std::copy_n(r, words_in_block, z);
  for (std::uint32_t row = 0; row < 8; ++row)
    permute<2>(z + std::size_t{16} * row);
  for (std::uint32_t column = 0; column < 8; ++column)
    permute<16>(z + std::size_t{2} * column);
  if (onto) {
    for (std::uint32_t i = 0; i < words_in_block; ++i)
      out.words[i] ^= z[i] ^ r[i];
  } else {
    for (std::uint32_t i = 0; i < words_in_block; ++i)
      out.words[i] = z[i] ^ r[i];
  }
}

struct shape {
  std::uint32_t blocks; // m'
  std::uint32_t lanes;
  std::uint32_t lane_length;    // q
  std::uint32_t segment_length; // q / SL
  std::uint32_t passes;
};
// Where a segment is.
struct position {
  std::uint32_t pass, lane, slice;
};

// The next 128 pairs J_1, J_2 that do not depend on the passphrase (3.4.1.2).
void next_addresses(const workspace& work) noexcept {
  ++work.counter.words[6];
  work.sum = work.counter; // G(0, counter)
  finish_block(work, work.addresses, false);
  work.sum = work.addresses; // G(0, G(0, counter))
  finish_block(work, work.addresses, false);
}

// The block that J_1 and J_2 refer to, for the block `index` of the segment at `at` (3.4.2).
std::size_t reference_block(const shape& all, const position& at, std::uint32_t index,
                            std::uint64_t pair) noexcept {
  const bool first_slice = at.pass == 0 && at.slice == 0;
  const std::uint32_t lane =
      first_slice ? at.lane : static_cast<std::uint32_t>(pair >> 32) % all.lanes;
  // |W|: the finished segments, of all four but this one or of those before it, and in this lane
  // the blocks of this segment too. The one just before this block is never among them.
  std::uint32_t size = (at.pass == 0 ? at.slice : slices - 1) * all.segment_length;
  if (lane == at.lane)
    size += index - 1;
  else if (index == 0)
    size -= 1;
  const std::uint64_t j1 = static_cast<std::uint32_t>(pair);
  const std::uint64_t x = (j1 * j1) >> 32;
  const auto back = static_cast<std::uint32_t>((size * x) >> 32);
  // W begins behind this segment, once all four are there.
  const std::uint32_t begin =
      at.pass == 0 || at.slice == slices - 1 ? 0 : (at.slice + 1) * all.segment_length;
  const auto place =
      static_cast<std::uint32_t>((std::uint64_t(begin) + size - 1 - back) % all.lane_length);
  return std::size_t(lane) * all.lane_length + place;
}

// The first block of a segment that fill_segment makes: two of each lane are there already.
constexpr std::uint32_t first_index(const position& at) noexcept {
  return at.pass == 0 && at.slice == 0 ? 2 : 0;
}

// The blocks `from` up to `to` of the segment, behind those that were made before.
void fill_segment(const shape& all, const position& at, std::uint32_t from, std::uint32_t to,
                  argon2_block* blocks, const workspace& work) noexcept {
  const bool independent = at.pass == 0 && at.slice < slices / 2;
  const std::uint32_t start = first_index(at);
  if (independent && from == start) {
    work.counter = {{at.pass, at.lane, at.slice, all.blocks, all.passes, type_id}};
  }
  argon2_block* const lane = blocks + std::size_t(at.lane) * all.lane_length;
  for (std::uint32_t i = from; i < to; ++i) {
    const std::uint32_t column = at.slice * all.segment_length + i;
    const argon2_block& before = lane[(column == 0 ? all.lane_length : column) - 1];
    if (independent && (i == start || i % words_in_block == 0))
      next_addresses(work);
    std::uint64_t pair = independent ? work.addresses.words[i % words_in_block] : before.words[0];
    if (!independent)
      detail::declassify(pair); // Argon2id's design: from here on the places tell of the words
    const argon2_block& reference = blocks[reference_block(all, at, i, pair)];
    for (std::uint32_t w = 0; w < words_in_block; ++w)
      work.sum.words[w] = before.words[w] ^ reference.words[w];
    finish_block(work, lane[column], at.pass != 0);
  }
}

// `bytes` of a block, which hold its words in little-endian order, made its words.
void words_from_bytes(argon2_block& block) noexcept {
  const auto* const bytes = reinterpret_cast<const std::byte*>(block.words);
  for (std::uint32_t w = 0; w < words_in_block; ++w)
    block.words[w] = load_le64(bytes + std::size_t{8} * w);
}

// The first two blocks of each lane (3.2 steps 3 and 4), from H_0 (step 1).
void fill_first_blocks(const shape& all, argon2_block* blocks,
                       std::span<const std::byte> h0) noexcept {
  for (std::uint32_t lane = 0; lane < all.lanes; ++lane)
    for (std::uint32_t column = 0; column < 2; ++column) {
      argon2_block& block = blocks[std::size_t(lane) * all.lane_length + column];
      detail::blake2b_state start = long_hash_of(sizeof block);
      start.update(h0);
      put_le32(start, column);
      put_le32(start, lane);
      long_hash(start, std::as_writable_bytes(std::span(block.words)));
      words_from_bytes(block);
    }
}

bool fits(std::size_t size) noexcept { return size <= std::numeric_limits<std::uint32_t>::max(); }

// `memory` is a run's, of cost.blocks().
shape shape_of(const argon2_cost& cost, std::span<const argon2_block> memory) noexcept {
  const auto blocks = static_cast<std::uint32_t>(memory.size() - argon2_cost::work_blocks);
  return {.blocks = blocks,
          .lanes = cost.lanes,
          .lane_length = blocks / cost.lanes,
          .segment_length = blocks / cost.lanes / slices,
          .passes = cost.passes};
}
workspace workspace_of(std::span<argon2_block> memory) noexcept {
  const auto last = memory.last<argon2_cost::work_blocks>();
  return {last[0], last[1], last[2], last[3]};
}

} // namespace

argon2id_start::argon2id_start(std::size_t size, input passphrase, input salt,
                               const argon2_cost& cost, input pepper, input associated)
    : cost_(cost), size_(static_cast<std::uint32_t>(size)) {
  if (!cost.valid() || size < 4 || salt.size() < 8 || !fits(size) || !fits(passphrase.size()) ||
      !fits(salt.size()) || !fits(pepper.size()) || !fits(associated.size()))
    raise<invalid_argument>(errc::invalid_argument);
  detail::blake2b_state first(sizeof h0_);
  for (const std::uint32_t word :
       {cost.lanes, size_, cost.memory_kib, cost.passes, version, type_id})
    put_le32(first, word);
  for (const input& part : {passphrase, salt, pepper, associated})
    put_sized(first, part);
  first.finish(h0_);
}
argon2id_start::~argon2id_start() { wipe(h0_); }

argon2id_run::argon2id_run(const argon2id_start& start, std::span<argon2_block> memory)
    : cost_(start.cost_), size_(start.size_) {
  if (memory.size() < cost_.blocks())
    raise<out_of_space>(errc::no_space);
  memory_ = memory.first(static_cast<std::size_t>(cost_.blocks()));
  index_ = first_index({.pass = 0, .lane = 0, .slice = 0});
  fill_first_blocks(shape_of(cost_, memory_), memory_.data(), start.h0_);
}

bool argon2id_run::fill(std::uint32_t blocks) noexcept {
  const shape all = shape_of(cost_, memory_);
  const workspace work = workspace_of(memory_);
  blocks = std::max(blocks, std::uint32_t{1});
  while (pass_ < all.passes) {
    const std::uint32_t to = index_ + std::min(blocks, all.segment_length - index_);
    fill_segment(all, {.pass = pass_, .lane = lane_, .slice = slice_}, index_, to, memory_.data(),
                 work);
    blocks -= to - index_;
    index_ = to;
    if (index_ < all.segment_length)
      return false;
    if (++lane_ == all.lanes) {
      lane_ = 0;
      if (++slice_ == slices) {
        slice_ = 0;
        ++pass_;
      }
    }
    index_ = first_index({.pass = pass_, .lane = lane_, .slice = slice_});
  }
  return true;
}

void argon2id_run::result(std::span<std::byte> out) noexcept {
  VTR_ASSERT(pass_ == cost_.passes && wiped_ == 0 && out.size() == size_);
  const shape all = shape_of(cost_, memory_);
  // The last column's sum (step 7), as bytes, and its hash (step 8).
  argon2_block& sum = workspace_of(memory_).sum;
  sum = {};
  for (std::uint32_t lane = 0; lane < all.lanes; ++lane)
    for (std::uint32_t w = 0; w < words_in_block; ++w)
      sum.words[w] ^= memory_[std::size_t(lane + 1) * all.lane_length - 1].words[w];
  words_from_bytes(sum);
  detail::blake2b_state last = long_hash_of(out.size());
  last.update(std::as_bytes(std::span(sum.words)));
  long_hash(last, out);
}

// Whoever finds the first blocks can try words without the memory and the passes.
bool argon2id_run::wipe(std::uint32_t blocks) noexcept {
  const auto next = memory_.subspan(wiped_, std::min<std::size_t>(blocks, memory_.size() - wiped_));
  crypto::wipe(std::as_writable_bytes(next));
  wiped_ += next.size();
  return wiped_ == memory_.size();
}
argon2id_run::~argon2id_run() { crypto::wipe(std::as_writable_bytes(memory_.subspan(wiped_))); }

void argon2id(std::span<std::byte> out, input passphrase, input salt, const argon2_cost& cost,
              std::span<argon2_block> memory, input pepper, input associated) {
  const argon2id_start start(out.size(), passphrase, salt, cost, pepper, associated);
  argon2id_run run(start, memory);
  while (!run.fill(std::numeric_limits<std::uint32_t>::max())) {
  }
  run.result(out);
}

} // namespace vtr::crypto
