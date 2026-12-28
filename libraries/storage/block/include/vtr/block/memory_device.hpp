// The simulated block device (decision 0051): RAM over caller storage, with a modelled
// volatile write cache and fault injection, satisfying io::block_device and
// io::event_source. Completions are delivered by poll(), never from the starting call.
//
// Storage, all the caller's (no allocation):
//   media  the durable image: what survives power loss. block_count = media.size() /
//          block_size.
//   cache  what reads see (the media plus every write the cache holds), media.size()
//          bytes. Empty for a write-through device (options::volatile_cache false): then a
//          write is on the media once it completes, and the log is unused.
//   log    copies of the unflushed writes, for replaying them at a power cut. When the log
//          or the record table (MaxPending) has no room for a write, the device writes
//          every unflushed write back to the media first, as a cache may at any time. A
//          write larger than the whole log (any write, when the log is empty) is still
//          unflushed: its record points at the cache, which holds its data until a later
//          write overlaps it (that later write first writes it back, as one does that
//          overlaps a write in flight, with the older ones that share a block with that).
//
// Durability model (the contract's, decision 0051): a flush writes back every write that had
// completed when it was submitted, and none in flight; a FUA write does that when it
// completes, with itself (the device has no native FUA). When a flush fails (fail_next())
// each write that it covered is on the media or is lost, as options::seed chooses, and stays
// so: reads go on seeing it until the power goes, and a later flush succeeds without it, as a
// file's does on Linux. Only writing it again helps (memory_options::failed_flush_loses).
// At a power cut (power_cut(), or the n-th write after cut_power_after_writes(n)) each
// unflushed write, in flight or completed, is independently kept, lost or torn, and the
// survivors land in a shuffled order, all chosen by the fault's seed; without a write cache,
// and for FUA, that is each write in flight. A torn write lands
// block by block: each block old, new, or part of each in any arrangement of bytes
// (tear_shape::any; tear_shape::new_prefix is the narrower earlier model). Every operation
// not yet completed then fails with io_failure, and the device stays off (every request
// fails with io_failure) until power_on(), which makes the cache the media again.
//
// Other faults: torn_blocks_fail() (what a cut tore cannot be read until it is written again,
// as on most drives; without it a torn block reads as its mixture), flip_bit() (silent media
// corruption), fail_reads() and fail_writes() (a
// range fails with io_failure, and a failed write changes nothing), fail_next() (the next n
// requests fail), stall (no completions until cleared), shuffle_completions (completions
// in a seeded random order), cancel_aborts (a canceled operation completes as canceled at
// the next poll; a canceled write has been applied, as the contract allows).
//
// Errors (decision 0096; concepts.hpp's block_device): every failure throws from the
// operation's awaiter, the lease back in its pool: invalid_argument (invalid_argument) for
// a request the checks refuse, state_conflict (read_only) for a write to a read-only
// device, io_failure (io_failure) for an injected failure, a failing range and a device
// whose power is off. Values: the bytes moved, canceled, and no_buffer_space when all
// QueueDepth slots are in flight. vtr/block/legacy.hpp has the old form.
//
// simulated_disk.hpp is this device with memory of its own and no limit on requests or writes: what
// a program's test wants. This one is for code that has its own memory, as an image has.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vtr/core/panic.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/op_table.hpp>
#include <vtr/io/slot_awaiter.hpp>

namespace vtr::block {

struct memory_options {
  std::uint32_t block_size = 512;
  std::uint32_t max_transfer_blocks = 256;
  std::uint32_t buffer_alignment = 1;
  bool volatile_cache = true;
  bool read_only = false;
  bool shuffle_completions = false; // complete in a seeded random order, not FIFO
  bool cancel_aborts = true;        // a cancel completes the operation as canceled
  // Whether a failed flush may lose what it covered. false: the writes stay unflushed, and the
  // next flush covers them. No disk promises that; for a test of something else.
  bool failed_flush_loses = true;
  // The disk says yes to a flush and to a FUA write, and leaves in its cache what they cover: a
  // power cut can take that. No contract allows it, and some disks and adapters do it.
  bool flush_lies = false;
  std::uint64_t seed = 1; // for shuffle_completions, and for what a failed flush loses
};

// The shape of a torn write.
enum class tear_shape : std::uint8_t {
  // Decision 0051's whole range: each block of a torn write is old, new, or (with
  // torn_blocks) part old and part new: new bytes before old ones, after them, or between
  // them, at any byte. Any number of its blocks may be torn.
  any,
  // The narrower model this device had before the storage review (P12S-33): each block
  // old or new, and at most one block cut, new bytes before old ones.
  new_prefix,
};

// What a power cut does to each unflushed write.
struct power_faults {
  std::uint64_t seed = 1;
  bool keep = true;        // a write may be kept whole
  bool lose = true;        // a write may be lost whole
  bool tear = true;        // a write may land in part (some of its blocks, or of their bytes)
  bool torn_blocks = true; // a block of a torn write may land in part (below a block)
  bool reorder = true;     // surviving writes land in a shuffled order
  tear_shape shape = tear_shape::any;
};
// Every unflushed write lost: what a fixture uses to check that flushed data is durable.
inline constexpr power_faults lose_every_unflushed_write{
    .keep = false, .lose = true, .tear = false, .torn_blocks = false, .reorder = false};

// A block of memory_device::torn_blocks_fail(). `covered`: the media cannot give it, and the
// cache has a later write of it, which a power cut may lose.
enum class block_health : std::uint8_t { sound, unreadable, covered };

struct memory_stats {
  std::uint64_t reads = 0, writes = 0, flushes = 0, fua_writes = 0, destages = 0, power_cuts = 0,
                writes_kept = 0, writes_lost = 0, writes_torn = 0, blocks_torn = 0,
                injected_failures = 0, canceled = 0, failed_off = 0;
};

namespace detail {
// splitmix64: a small seeded generator for the fault choices (not for secrets).
struct fault_rng {
  std::uint64_t s;
  std::uint64_t next() noexcept {
    std::uint64_t z = (s += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
  }
  std::uint64_t below(std::uint64_t n) noexcept { return n ? next() % n : 0; }
};

enum class op_kind : std::uint8_t { read, write, flush };
struct mem_payload {
  op_kind kind = op_kind::read;
  bool cancel_requested = false;
};
struct done_entry {
  io::op_id id;
  std::int64_t result;
};
// Where a record's data is: in the log at its offset; in the cache's blocks (a write too
// large for the log); in the lease of the operation, which holds it until it completes (a
// device without a cache).
enum class place : std::uint8_t { log, cache, lease };
// A write that the media does not have yet. `completed` and `through` are of the operation
// `id`: whether it has completed, and whether it is durable from then on.
struct pending_write {
  std::uint64_t lba;
  std::uint32_t count;
  place where;
  bool completed, through;
  bool lands = false; // for land_before() alone
  std::size_t log_offset;
  const std::byte* lent;
  io::op_id id;
};

// What a device keeps its requests and its unflushed writes in: arrays of the sizes that its type
// names. simulated_disk.hpp has the one for the sizes 0 and 0, which grows.
template <std::size_t QueueDepth, std::size_t MaxPending>
struct device_tables {
  static_assert(QueueDepth >= 1 && QueueDepth <= 4096);
  static_assert(MaxPending >= 1);
  static constexpr bool grows = false;
  static constexpr std::uint32_t queue_depth = QueueDepth;
  using table_type = io::op_table<mem_payload, QueueDepth>;
  using done_type = std::array<done_entry, QueueDepth>;
  using records_type = std::array<pending_write, MaxPending>;
  static table_type make_table() noexcept { return table_type(); }
};
} // namespace detail

template <std::size_t QueueDepth = 8, std::size_t MaxPending = 64>
class memory_device {
  using tables = detail::device_tables<QueueDepth, MaxPending>;
  using table_type = typename tables::table_type;
  using slot = typename table_type::slot;

  struct read_params {
    std::uint64_t lba;
    std::uint32_t count;
  };
  struct write_params {
    std::uint64_t lba;
    io::block_write option;
  };
  // Converted (decision 0096): failures throw through io::raise_block_failure.
  struct ops_common : io::block_failures {
    using backend_type = memory_device;
    using table_type = memory_device::table_type;
    static table_type& table(memory_device& d) noexcept { return d.table_; }
    static void cancel(memory_device& d, slot& s) noexcept {
      if (d.opts_.cancel_aborts)
        s.payload.cancel_requested = true;
    }
  };

public:
  // Nobody can put another medium in (vtr/drive/drive.hpp).
  static constexpr bool medium_stays = true;

  struct read_ops : ops_common {
    using params_type = read_params;
    using result_type = io::completion<std::size_t>;
    static io::result<bool> submit(memory_device& d, slot& s, const read_params& p) noexcept {
      return d.submit_read(s, p);
    }
    static result_type finish(memory_device&, slot& s) noexcept {
      if (s.result < 0)
        return {std::unexpected(static_cast<io::error>(-s.result)), std::move(s.buffer)};
      s.buffer.commit(static_cast<std::uint32_t>(s.result));
      return {static_cast<std::size_t>(s.result), std::move(s.buffer)};
    }
    static result_type fail(io::error e, vtr::lease&& l) noexcept {
      return {std::unexpected(e), std::move(l)};
    }
  };
  struct write_ops : ops_common {
    using params_type = write_params;
    using result_type = io::completion<std::size_t>;
    static io::result<bool> submit(memory_device& d, slot& s, const write_params& p) noexcept {
      return d.submit_write(s, p);
    }
    static result_type finish(memory_device&, slot& s) noexcept {
      if (s.result < 0)
        return {std::unexpected(static_cast<io::error>(-s.result)), std::move(s.buffer)};
      return {static_cast<std::size_t>(s.result), std::move(s.buffer)};
    }
    static result_type fail(io::error e, vtr::lease&& l) noexcept {
      return {std::unexpected(e), std::move(l)};
    }
  };
  struct flush_ops : ops_common {
    using params_type = int;
    using result_type = io::result<void>;
    static io::result<bool> submit(memory_device& d, slot& s, const int&) noexcept {
      return d.submit_flush(s);
    }
    static result_type finish(memory_device&, slot& s) noexcept {
      if (s.result < 0)
        return std::unexpected(static_cast<io::error>(-s.result));
      return {};
    }
    static result_type fail(io::error e, vtr::lease&&) noexcept { return std::unexpected(e); }
  };

  memory_device(const memory_options& o, std::span<std::byte> media, std::span<std::byte> cache,
                std::span<std::byte> log) noexcept
      : opts_(o), media_(media), cache_(cache), log_(log), rng_{o.seed} {
    VTR_ASSERT(o.block_size >= 512 && (o.block_size & (o.block_size - 1)) == 0);
    VTR_ASSERT(media.size() >= o.block_size);
    if (o.volatile_cache) {
      VTR_ASSERT(cache.size() == media.size());
      std::memcpy(cache_.data(), media_.data(), media_.size());
    }
    geometry_.block_size = o.block_size;
    geometry_.block_count = media.size() / o.block_size;
    geometry_.max_transfer_blocks = o.max_transfer_blocks;
    geometry_.buffer_alignment = o.buffer_alignment;
    geometry_.queue_depth = tables::queue_depth;
    geometry_.read_only = o.read_only;
    geometry_.volatile_cache = o.volatile_cache;
    geometry_.native_fua = false;
  }
  memory_device(const memory_device&) = delete;
  memory_device& operator=(const memory_device&) = delete;

  // --- io::block_device ------------------------------------------------------------------
  [[nodiscard]] io::block_geometry geometry() const noexcept { return geometry_; }
  io::slot_awaiter<read_ops> read_blocks(std::uint64_t lba, std::uint32_t count, vtr::lease l,
                                         io::cancel_token t = {}) noexcept {
    return {*this, std::move(l), read_params{lba, count}, t};
  }
  io::slot_awaiter<write_ops> write_blocks(std::uint64_t lba, vtr::lease l, io::cancel_token t = {},
                                           io::block_write o = io::block_write::none) noexcept {
    return {*this, std::move(l), write_params{lba, o}, t};
  }
  io::slot_awaiter<flush_ops> flush(io::cancel_token t = {}) noexcept {
    return {*this, vtr::lease{}, 0, t};
  }

  // --- io::event_source: completes what the device has finished --------------------------
  bool poll() noexcept {
    if (stall || done_count_ == 0)
      return false;
    // Only what was done on entry: a resumed caller may submit more.
    std::size_t n = done_count_;
    bool any = false;
    while (n-- > 0 && done_count_ > 0) {
      std::size_t pick = 0;
      if (opts_.shuffle_completions)
        pick = static_cast<std::size_t>(rng_.below(done_count_));
      const done_entry e = done_[pick];
      for (std::size_t i = pick; i + 1 < done_count_; ++i)
        done_[i] = done_[i + 1];
      --done_count_;
      slot* s = table_.lookup(e.id);
      std::int64_t res = e.result;
      if (res >= 0) // while the slot still has the lease, which may hold the data
        write_completed(e.id);
      if (s != nullptr && s->payload.cancel_requested && res >= 0) {
        res = -static_cast<std::int64_t>(io::error::canceled);
        ++stats_.canceled;
      }
      if (auto h = table_.complete(e.id, res))
        h.resume();
      any = true;
    }
    return any;
  }

  // --- faults ------------------------------------------------------------------------------
  bool stall = false; // no completions until cleared

  // Power fails now: the unflushed writes land as `f` chooses; every operation not yet
  // completed fails; the device is off until power_on().
  void power_cut(const power_faults& f) noexcept {
    ++stats_.power_cuts;
    replay_pending(f);
    record_count_ = 0;
    log_used_ = 0;
    powered_ = false;
    for (std::size_t i = 0; i < done_count_; ++i)
      done_[i].result = -static_cast<std::int64_t>(io::error::io_failure);
  }
  // The n-th write from now (1: the next) is the last one the device takes: it is
  // accepted, then power fails with `f` while it is still in flight.
  void cut_power_after_writes(std::uint64_t n, const power_faults& f) noexcept {
    cut_after_ = n;
    cut_faults_ = f;
  }
  [[nodiscard]] bool powered() const noexcept { return powered_; }
  // Power returns: what reads see is the media as the power cut left it.
  void power_on() noexcept {
    if (opts_.volatile_cache)
      std::memcpy(cache_.data(), media_.data(), media_.size());
    std::ranges::replace(health_, block_health::covered, block_health::unreadable);
    powered_ = true;
    cut_after_ = 0;
  }
  // From now on a block that a power cut tears fails its reads with io_failure until it is
  // written, as on a drive that checks its sectors. `health`: a state for each block, all of
  // them `sound` on a new disk; it must outlive the device, and a device made over the same
  // media goes on with it. `sector_blocks`: the blocks of one sector of the drive, which share
  // that fate, also those that were not being written (8 where it reports blocks of 512 bytes
  // and has sectors of 4096).
  void torn_blocks_fail(std::span<block_health> health, std::uint32_t sector_blocks = 1) noexcept {
    VTR_ASSERT(health.size() == geometry_.block_count && sector_blocks != 0);
    health_ = health;
    sector_blocks_ = sector_blocks;
  }
  // Flips bit `bit` (0 = the first byte's least significant) of block `lba`, in the
  // media and in what reads see.
  void flip_bit(std::uint64_t lba, std::uint32_t bit) noexcept {
    const std::size_t at = static_cast<std::size_t>(lba) * opts_.block_size + bit / 8;
    VTR_ASSERT(at < media_.size());
    const auto mask = static_cast<std::byte>(1u << (bit % 8));
    media_[at] ^= mask;
    if (opts_.volatile_cache)
      cache_[at] ^= mask;
  }
  // Reads (or writes) touching [first, first + count) fail with io_failure; a failed write
  // changes nothing. count 0 removes the fault; a range past the last LBA reaches the end.
  void fail_reads(std::uint64_t first, std::uint64_t count) noexcept {
    bad_reads_ = {first, count};
  }
  void fail_writes(std::uint64_t first, std::uint64_t count) noexcept {
    bad_writes_ = {first, count};
  }
  // The next n requests (any kind) fail with io_failure. A flush among them may lose writes
  // for good (the header comment).
  void fail_next(std::uint32_t n) noexcept { fail_next_ = n; }

  // What the media holds now (after a power cut: what survived), and what reads see.
  [[nodiscard]] std::span<const std::byte> media() const noexcept { return media_; }
  [[nodiscard]] std::span<const std::byte> visible() const noexcept {
    return opts_.volatile_cache ? std::span<const std::byte>(cache_) : media_;
  }
  [[nodiscard]] std::size_t unflushed() const noexcept { return record_count_; }
  [[nodiscard]] std::size_t in_flight() const noexcept { return table_.in_use(); }
  [[nodiscard]] const memory_stats& stats() const noexcept { return stats_; }
  [[nodiscard]] const io::op_table_stats& table_stats() const noexcept { return table_.stats(); }

private:
  struct range {
    std::uint64_t first = 0, count = 0;
    // Without computing first + count, which may wrap (then the range reaches the end).
    [[nodiscard]] bool hits(std::uint64_t lba, std::uint64_t n) const noexcept {
      if (count == 0)
        return false;
      return lba >= first ? lba - first < count : first - lba < n;
    }
  };
  using place = detail::place;
  using record = detail::pending_write;
  using done_entry = detail::done_entry;

  std::span<std::byte> view() noexcept { return opts_.volatile_cache ? cache_ : media_; }
  std::span<std::byte> at(std::span<std::byte> image, std::uint64_t lba,
                          std::uint32_t count) const noexcept {
    return image.subspan(static_cast<std::size_t>(lba) * opts_.block_size,
                         std::size_t{count} * opts_.block_size);
  }
  void finish_later(slot& s, std::int64_t result) noexcept {
    VTR_ASSERT(done_count_ < done_.size());
    done_[done_count_++] = {table_.id_of(s), result};
  }
  static constexpr std::int64_t err(io::error e) noexcept { return -static_cast<std::int64_t>(e); }
  // A request the device takes but fails (off, or an injected failure).
  bool injected_failure() noexcept {
    if (!powered_) {
      ++stats_.failed_off;
      return true;
    }
    if (fail_next_ > 0) {
      --fail_next_;
      ++stats_.injected_failures;
      return true;
    }
    return false;
  }

  // Whether there is room for one more request, which logs `bytes`: a device that grows takes the
  // memory here. Without it the request is refused (no_buffer_space), and nothing has changed.
  bool has_room(std::size_t bytes) noexcept {
    if constexpr (tables::grows)
      return tables::make_room(done_, done_count_, records_, record_count_, log_,
                               log_used_ + bytes);
    return true;
  }

  io::result<bool> submit_read(slot& s, const read_params& p) noexcept {
    if (!has_room(0))
      return std::unexpected(io::error::no_buffer_space);
    s.payload.kind = detail::op_kind::read;
    auto bytes = io::check_block_read(geometry_, p.lba, p.count, s.buffer);
    if (!bytes)
      return std::unexpected(bytes.error());
    ++stats_.reads;
    if (injected_failure() || bad_reads_.hits(p.lba, p.count) || unreadable(p.lba, p.count)) {
      finish_later(s, err(io::error::io_failure));
      return false;
    }
    std::memcpy(s.buffer.spare().data(), at(view(), p.lba, p.count).data(), *bytes);
    finish_later(s, *bytes);
    return false;
  }

  io::result<bool> submit_write(slot& s, const write_params& p) noexcept {
    if (!has_room(opts_.volatile_cache ? s.buffer.size() : 0))
      return std::unexpected(io::error::no_buffer_space);
    s.payload.kind = detail::op_kind::write;
    auto count = io::check_block_write(geometry_, p.lba, s.buffer);
    if (!count)
      return std::unexpected(count.error());
    ++stats_.writes;
    if (injected_failure() || bad_writes_.hits(p.lba, *count)) {
      finish_later(s, err(io::error::io_failure));
      return false;
    }
    const auto data = s.buffer.bytes();
    const bool fua = p.option == io::block_write::fua;
    if (fua)
      ++stats_.fua_writes;
    // A record whose data is the cache's must not see its blocks change, and of two writes in
    // flight to one block the later one stays: write these back first, as a cache may at any time.
    land_before(p.lba, *count);
    if (opts_.volatile_cache)
      std::memcpy(at(cache_, p.lba, *count).data(), data.data(), data.size());
    if (!health_.empty())
      std::ranges::replace(health_.subspan(static_cast<std::size_t>(p.lba), *count),
                           block_health::unreadable, block_health::covered);
    keep_record({.lba = p.lba,
                 .count = *count,
                 .where = opts_.volatile_cache ? place::log : place::lease,
                 .completed = false,
                 .through = fua || !opts_.volatile_cache,
                 .log_offset = 0,
                 .lent = data.data(),
                 .id = table_.id_of(s)},
                data);
    finish_later(s, static_cast<std::int64_t>(data.size()));
    if (cut_after_ != 0 && --cut_after_ == 0)
      power_cut(cut_faults_);
    return false;
  }

  io::result<bool> submit_flush(slot& s) noexcept {
    if (!has_room(0))
      return std::unexpected(io::error::no_buffer_space);
    s.payload.kind = detail::op_kind::flush;
    ++stats_.flushes;
    if (injected_failure()) {
      if (powered_ && opts_.failed_flush_loses)
        settle([](const record& r) { return r.completed; },
               [this](const record&) { return rng_.below(2) == 0; });
      finish_later(s, err(io::error::io_failure));
      return false;
    }
    if (!opts_.flush_lies)
      destage_completed();
    finish_later(s, 0);
    return false;
  }

  // Writes back the records that a write to these blocks waits for (submit_write()), with every
  // older one that shares a block with one of them, which would else land over it later. No other:
  // that would make safe what nobody flushed.
  void land_before(std::uint64_t lba, std::uint32_t count) noexcept {
    const auto meet = [](std::uint64_t a, std::uint64_t a_count, const record& r) {
      return r.lba < a + a_count && a < r.lba + r.count;
    };
    bool any = false;
    for (std::size_t i = record_count_; i-- > 0;) {
      record& r = records_[i];
      r.lands = (r.where == place::cache || !r.completed) && meet(lba, count, r);
      for (std::size_t later = i + 1; any && !r.lands && later < record_count_; ++later)
        r.lands = records_[later].lands && meet(records_[later].lba, records_[later].count, r);
      any |= r.lands;
    }
    if (any)
      settle([](const record& r) { return r.lands; }, [](const record&) { return true; });
  }
  const std::byte* data_of(const record& r) const noexcept {
    switch (r.where) {
    case place::cache:
      return cache_.data() + static_cast<std::size_t>(r.lba) * opts_.block_size;
    case place::lease:
      return r.lent;
    case place::log:
      break;
    }
    return log_.data() + r.log_offset;
  }
  // Adds the record of a write, with a copy of its data in the log where it goes there.
  void keep_record(record r, std::span<const std::byte> data) noexcept {
    const bool logged = r.where == place::log && log_.size() >= data.size();
    if (record_count_ == records_.size() || (logged && log_.size() - log_used_ < data.size()))
      destage_all();
    if (logged) {
      std::memcpy(log_.data() + log_used_, data.data(), data.size());
      r.log_offset = log_used_;
      log_used_ += data.size();
    } else if (r.where == place::log) {
      r.where = place::cache; // larger than the whole log
    }
    records_[record_count_++] = r;
  }
  // Takes the records that `which` says off the table, oldest first, and writes those back
  // that `lands` says. The others move up, their data in the log too.
  template <class Which, class Lands>
  void settle(Which which, Lands lands) noexcept {
    std::size_t kept = 0, used = 0;
    for (std::size_t i = 0; i < record_count_; ++i) {
      record r = records_[i];
      const std::size_t bytes = std::size_t{r.count} * opts_.block_size;
      if (which(r)) {
        if (lands(r))
          land(r.lba, r.count, data_of(r));
        continue;
      }
      if (r.where == place::log) {
        std::memmove(log_.data() + used, log_.data() + r.log_offset, bytes);
        r.log_offset = used;
        used += bytes;
      }
      records_[kept++] = r;
    }
    if (kept != record_count_)
      ++stats_.destages;
    record_count_ = kept;
    log_used_ = used;
  }
  void destage_all() noexcept {
    settle([](const record&) { return true; }, [](const record&) { return true; });
  }
  void destage_completed() noexcept {
    settle([](const record& r) { return r.completed; }, [](const record&) { return true; });
  }
  // The operation `id` completes. A write is unflushed from now on, or durable.
  void write_completed(io::op_id id) noexcept {
    for (std::size_t i = 0; i < record_count_; ++i) {
      record& r = records_[i];
      if (r.id.pack() != id.pack() || r.completed)
        continue;
      r.completed = true;
      if (r.through && !opts_.flush_lies)
        destage_completed();
      return;
    }
  }
  // Block `b` of a torn write lands in part: the new bytes are a prefix, a suffix or a
  // range between old ones, at least one byte of each.
  static void tear_block(detail::fault_rng& rng, std::byte* dst, const std::byte* from,
                         std::uint32_t bs) noexcept {
    std::size_t lo = 0, hi = bs;
    switch (rng.below(3)) {
    case 0: // new, then old
      hi = 1 + static_cast<std::size_t>(rng.below(bs - 1));
      break;
    case 1: // old, then new
      lo = 1 + static_cast<std::size_t>(rng.below(bs - 1));
      break;
    default: // old, new, old
      lo = 1 + static_cast<std::size_t>(rng.below(bs - 2));
      hi = lo + 1 + static_cast<std::size_t>(rng.below(bs - 1 - lo));
      break;
    }
    std::memcpy(dst + lo, from + lo, hi - lo);
  }
  // The power-cut outcome of the unflushed writes.
  void replay_pending(const power_faults& f) noexcept {
    detail::fault_rng rng{f.seed};
    if (f.reorder)
      for (std::size_t i = record_count_; i > 1; --i)
        std::swap(records_[i - 1], records_[static_cast<std::size_t>(rng.below(i))]);
    const std::uint32_t bs = opts_.block_size;
    for (std::size_t k = 0; k < record_count_; ++k) {
      const record& r = records_[k];
      const std::byte* src = data_of(r);
      // 0: kept whole; 1: lost; 2: torn. Each fate only when enabled; one not enabled is
      // kept (or, when keeping is not enabled either, lost or torn).
      unsigned fate = static_cast<unsigned>(rng.below(3));
      if ((fate == 1 && !f.lose) || (fate == 2 && !f.tear))
        fate = 0;
      if (fate == 0 && !f.keep)
        fate = f.lose ? 1 : f.tear ? 2 : 0;
      if (fate == 0) {
        ++stats_.writes_kept;
        land(r.lba, r.count, src);
        continue;
      }
      if (fate == 1) {
        ++stats_.writes_lost;
        continue;
      }
      ++stats_.writes_torn;
      if (f.shape == tear_shape::any) {
        for (std::uint32_t b = 0; b < r.count; ++b) {
          auto dst = at(media_, r.lba + b, 1);
          const std::byte* from = src + std::size_t{b} * bs;
          const auto choice = rng.below(f.torn_blocks ? 3 : 2); // 0 old, 1 new, 2 torn
          if (choice == 1) {
            land(r.lba + b, 1, from);
          } else if (choice == 2) {
            tear_block(rng, dst.data(), from, bs);
            spoil(r.lba + b);
          }
        }
        continue;
      }
      const std::uint32_t cut_block =
          f.torn_blocks ? static_cast<std::uint32_t>(rng.below(r.count)) : r.count;
      for (std::uint32_t b = 0; b < r.count; ++b) {
        auto dst = at(media_, r.lba + b, 1);
        const std::byte* from = src + std::size_t{b} * bs;
        if (b == cut_block) { // lands only up to a byte offset within the block
          const std::size_t upto = 1 + static_cast<std::size_t>(rng.below(bs - 1));
          std::memcpy(dst.data(), from, upto);
          spoil(r.lba + b);
        } else if (rng.below(2) == 0) {
          land(r.lba + b, 1, from);
        }
      }
    }
  }
  // `count` blocks reach the media whole.
  void land(std::uint64_t lba, std::uint32_t count, const std::byte* from) noexcept {
    std::memcpy(at(media_, lba, count).data(), from, std::size_t{count} * opts_.block_size);
    if (!health_.empty())
      std::ranges::fill(health_.subspan(static_cast<std::size_t>(lba), count), block_health::sound);
  }
  // Block `lba` was torn: with torn_blocks_fail() its whole sector cannot be read.
  void spoil(std::uint64_t lba) noexcept {
    ++stats_.blocks_torn;
    if (health_.empty())
      return;
    const auto first = static_cast<std::size_t>(lba / sector_blocks_ * sector_blocks_);
    const std::size_t count = std::min<std::size_t>(sector_blocks_, health_.size() - first);
    std::ranges::fill(health_.subspan(first, count), block_health::unreadable);
  }
  [[nodiscard]] bool unreadable(std::uint64_t lba, std::uint32_t count) const noexcept {
    return !health_.empty() &&
           std::ranges::contains(health_.subspan(static_cast<std::size_t>(lba), count),
                                 block_health::unreadable);
  }

  memory_options opts_;
  io::block_geometry geometry_{};
  std::span<std::byte> media_, cache_, log_;
  table_type table_ = tables::make_table();
  typename tables::done_type done_{};
  std::size_t done_count_ = 0;
  typename tables::records_type records_{};
  std::size_t record_count_ = 0;
  std::size_t log_used_ = 0;
  detail::fault_rng rng_;
  memory_stats stats_{};
  range bad_reads_{}, bad_writes_{};
  std::uint32_t fail_next_ = 0;
  std::uint64_t cut_after_ = 0;
  power_faults cut_faults_{};
  std::span<block_health> health_; // empty: a torn block can be read
  std::uint32_t sector_blocks_ = 1;
  bool powered_ = true;
};

static_assert(io::block_device<memory_device<>>);
static_assert(io::event_source<memory_device<>>);

} // namespace vtr::block
