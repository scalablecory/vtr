// A serial NOR flash part on an SPI bus as a flash::device (decision 0218): any part whose
// SFDP table (vtr/spi_nor/sfdp.hpp) says how large it is and how it erases, over any
// spi::device, one data line each way.
//
// open() wakes the part, waits until it is not busy (a reset of the board does not reset the
// part, which may be in the middle of an erase), asks for its identity and its table, brings
// it to four address bytes where it needs them, and looks at its protection bits. A part
// that does not answer, stays busy, or has a table that is missing or that this driver
// cannot use ends in a throw, never in a guessed geometry. The part is not reset: a reset
// during a program or an erase may corrupt data.
//
// Each piece of a program (at most a page) or of an erase (one erase command) is:
//   06h, then the status register: the write enable latch must be set, or the part did not
//     hear the command;
//   the command;
//   the status until the part is ready, after its typical time and then every eighth of
//     that, for at most the time the table gives;
//   the part's failure flags, where it has some, and the latch again: a part clears it when
//     it has done the work, so a latch still set means that it did not. The flags and the
//     latch are then cleared.
// A read is one command for as much as the driver's buffer holds.
//
// When the time runs out the operation throws io_failure (timed_out). From then on, and
// after an operation whose task was destroyed, the next operation first waits for the part,
// for what is left of that time, and sends it only status reads until it is ready.
//
// Buffers. spi::device takes a command and its data in one lease, and a flash operation's
// lease holds only data, so every operation takes a buffer from `Buffers` and copies its
// data through it, a piece at a time. The buffer must have `min_buffer` bytes, and has room
// for whole pages from `whole_page_buffer` bytes on.
//
// The bodies are in detail/device_impl.hpp.
#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/flash/flash.hpp>
#include <vtr/flash/turn.hpp>
#include <vtr/io/block.hpp>
#include <vtr/io/stream.hpp>
#include <vtr/spi/spi.hpp>
#include <vtr/spi_nor/commands.hpp>
#include <vtr/spi_nor/part.hpp>
#include <vtr/spi_nor/sfdp.hpp>
#include <vtr/sync/sync.hpp>
#include <vtr/time/time.hpp>

namespace vtr::spi_nor {

// The smallest buffer the driver works with, and the smallest one that holds a page of 256
// bytes with its command.
inline constexpr std::uint32_t min_buffer = 80, whole_page_buffer = 270;

// What the table does not say, or says wrong.
struct device_config {
  // The size of what is programmed once between erases. 16 for a part that corrects errors
  // over 16-byte units: with 1 there, two programs that share a unit switch its correction
  // off or fail. The table does not name such a part.
  std::uint32_t program_unit = 1;
  // Whether a write enable latch still set after a program or an erase is a failure. Turn it
  // off only for a part that does not clear the latch: without it a program or an erase that
  // the part did not execute can pass for done.
  bool clears_write_latch = true;
  // The status register's bits that protect the array when they are not all 0. The default
  // takes bits 2 to 5; a part with failure flags in bits 5 and 6 has no protection there.
  std::uint8_t protection_bits = 0x3c;
  // How long open() waits for a part that is busy.
  time::duration open_limit = time::seconds(5);
  // Called once by open() with the part's identity and what its table says (an empty `part`
  // when the table is missing or cannot be used), to correct it. What it leaves must be
  // valid(). It must not throw.
  void (*correct)(const jedec_id&, part&) noexcept = nullptr;

  [[nodiscard]] constexpr bool valid() const noexcept {
    return std::has_single_bit(program_unit) && open_limit > time::duration{};
  }
};

// Counts since the device was made.
struct device_stats {
  std::uint64_t reads = 0, pages = 0, erases = 0; // commands that ended well
  std::uint64_t latch_refused = 0; // the part did not take a write enable: nothing was sent
  std::uint64_t latch_left = 0;    // the latch was still set after a program or an erase
  std::uint64_t flagged = 0;       // the part's failure flags were set after one
  std::uint64_t timeouts = 0;      // waits that ran out
  std::uint64_t polls = 0;         // looks at the status while waiting
};

// See the header comment. Every operation is one coroutine frame, and a program and an
// erase two more under it.
template <spi::device Spi, io::buffer_source Buffers>
class device {
public:
  // `spi` (mode 0 or 3, 8-bit words, most significant bit first, the part's fast-read
  // clock) and `buffers` must outlive the device, and the device its operations. Throws:
  // `invalid_argument` when the configuration is not valid() or the buffers are smaller
  // than min_buffer.
  device(exec::executor& ex, Spi& spi, Buffers& buffers, device_config config = {});
  device(const device&) = delete;
  device& operator=(const device&) = delete;

  // Finds the part and makes the device usable (the header comment). It may be called again
  // after it failed, or to look at the part anew. It waits for the piece on its way, also one
  // that an operation gave up on, for up to `open_limit`; an operation that has more pieces
  // to do then ends, whether this succeeds or not. Values: canceled; no_buffer_space when
  // there was no buffer. Throws: `io_failure` with not_connected for a part that does not
  // answer, timed_out for one that stays busy, or what the bus failed with;
  // `invalid_argument` (unsupported) for a part whose table is missing or not usable:
  // table() says which.
  task<io::outcome<void>> open(io::cancel_token token = {});

  // flash::device's operations, values and throws. Before open() succeeded each throws
  // `state_conflict` (closed), and the geometry is empty. So does one that an open() came
  // between two pieces of, never having written elsewhere than it was asked to: a prefix of a
  // program's bytes or of an erase's sectors is done, and which is not known.
  [[nodiscard]] flash::geometry geometry() const noexcept {
    return {part_.bytes, config_.program_unit, part_.erases[0].bytes,
            std::min(part_.page, part_.erases[0].bytes)};
  }
  task<io::completion<std::size_t>> read(std::uint64_t offset, std::uint32_t bytes, vtr::lease into,
                                         io::cancel_token token = {});
  task<io::completion<std::size_t>> program(std::uint64_t offset, vtr::lease data,
                                            io::cancel_token token = {});
  task<io::outcome<void>> erase(std::uint64_t offset, std::uint64_t bytes,
                                io::cancel_token token = {});

  // The protection bits set at open() protect something (protects() in commands.hpp): programs
  // and erases throw. Protection that does not show in those bits does not show here.
  [[nodiscard]] bool read_only() const noexcept { return protects(id_, protection_); }
  // Those bits, as the status register has them. A caller whose part's data sheet says that
  // they protect nothing leaves them out of device_config::protection_bits.
  [[nodiscard]] std::uint8_t protection() const noexcept { return protection_; }
  // What open() found, also when it threw because of it.
  [[nodiscard]] const jedec_id& id() const noexcept { return id_; }
  [[nodiscard]] sfdp_status table() const noexcept { return table_; }
  [[nodiscard]] const part& description() const noexcept { return part_; }
  [[nodiscard]] const device_stats& stats() const noexcept { return stats_; }

private:
  using failure = std::optional<io::error>; // nullopt: none

  // One SPI transaction over the bytes [at, at + write + read) of `buffer`, which holds the
  // buffer again afterwards. Awaiting it gives the failure.
  class transaction {
    using transfer = decltype(std::declval<Spi&>().transfer(
        std::declval<vtr::lease>(), std::declval<const spi::message&>(), io::cancel_token{}));

  public:
    transaction(Spi& spi, vtr::lease& buffer, std::uint32_t at, std::uint32_t write,
                std::uint32_t read) noexcept;
    transaction(const transaction&) = delete;
    transaction& operator=(const transaction&) = delete;
    bool await_ready() noexcept { return transfer_.await_ready(); }
    template <class Promise>
    auto await_suspend(std::coroutine_handle<Promise> waiting) noexcept {
      return transfer_.await_suspend(waiting);
    }
    failure await_resume();

  private:
    vtr::lease* buffer_;
    transfer transfer_;
  };

  // A command of one byte, with `reply` bytes read after it: see reply_byte.
  transaction ask(vtr::lease& buffer, std::uint8_t opcode, std::uint32_t reply = 0) noexcept;
  static std::uint8_t reply_byte(const vtr::lease& buffer, std::uint32_t i = 0) noexcept;
  // Puts a command, and the data it carries, where `transaction` finds them (command_at).
  static void place(vtr::lease& buffer, const command& start,
                    std::span<const std::byte> data = {}) noexcept;

  // Looks at the part's status at once and then every `interval` until it is ready (status_
  // then holds it) or `until` has passed (timed_out).
  task<failure> wait_ready(vtr::lease& buffer, time::duration interval, time::instant until);
  // Clears the part's failure flags and its write enable latch.
  task<failure> clear_failure(vtr::lease& buffer);
  // Waits out what an operation before this one left unsettled.
  task<failure> settle(vtr::lease& buffer);
  // Runs the program or erase placed in `buffer`, `bytes` long.
  task<failure> change(vtr::lease& buffer, std::uint32_t bytes, duration_range takes);
  task<failure> find_part(vtr::lease& buffer, io::cancel_token token);
  task<failure> prepare_part(vtr::lease& buffer);

  static constexpr std::uint32_t command_at = 8; // after the one-byte commands and replies

  exec::executor* ex_;
  Spi* spi_;
  Buffers* buffers_;
  device_config config_;
  sync::semaphore turns_;
  part part_; // empty until open() succeeded
  jedec_id id_;
  sfdp_status table_ = sfdp_status::reading;
  device_stats stats_;
  std::uint8_t status_ = 0;     // the last one that wait_ready() read
  std::uint8_t protection_ = 0; // the protection bits that open() found set
  bool open_ = false;
  std::uint32_t opens_ = 0; // how often open() began; an operation from before it ends
  // A program or erase command may have been sent, and the part was not seen ready since or
  // may still have its failure flags set: no other command goes out before settle() has
  // succeeded. settled_by_ bounds its wait.
  bool unsettled_ = false;
  time::instant settled_by_{};
};

} // namespace vtr::spi_nor

#include <vtr/spi_nor/detail/device_impl.hpp> // IWYU pragma: export
