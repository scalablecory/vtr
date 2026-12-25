// The BCM2835 BSC (Broadcom Serial Controller, `brcm,bcm2835-i2c`: BSC0 at 0x7e205000,
// BSC1 at 0x7e804000, BSC2 at 0x7e805000), the no-OS implementation of decision 0088's
// I²C controller. Written from the BCM2835 ARM Peripherals manual, chapter 3, its
// errata, and the sequence Linux's i2c-bcm2835 uses for repeated STARTs:
//   C     0x00  I2CEN 15, INTR 10, INTT 9, INTD 8, ST 7, CLEAR 5:4, READ 0
//   S     0x04  CLKT 9, ERR 8 (W1C), RXF 7, TXE 6, RXD 5, TXD 4, RXR 3, TXW 2,
//               DONE 1 (W1C), TA 0
//   DLEN  0x08  bytes to move; read while TA or DONE: the bytes still to move
//   A     0x0c  the 7-bit address
//   FIFO  0x10  16 bytes each way
//   DIV   0x14  CDIV: SCL = core clock / CDIV (even; 0 is 32768)
//   DEL   0x18  FEDL 31:16, REDL 15:0: data delays in core clocks
//   CLKT  0x1c  TOUT: SCL cycles a target may stretch before CLKT is set
//
// The driver is polled: poll() moves bytes between the lease and the FIFO, starts the
// next segment and completes the transaction. A transaction:
//   - DIV, DEL and CLKT for the device's rate; A; status cleared (write 1); the FIFO
//     cleared with C = CLEAR alone (I2CEN off: QEMU starts a transfer on any write of
//     I2CEN); DLEN and C = I2CEN | ST (| READ) for the first segment.
//   - A write segment's bytes go into the FIFO while TXD says there is room.
//   - A repeated START: when every byte of a write segment has left the FIFO (DLEN reads
//     0 and TXE is set: a DLEN of 0 with bytes still queued is the segment before, its
//     START not taken yet) and the controller has not finished (no DONE), the next
//     segment's DLEN and C = I2CEN | ST (| READ) are written; the controller sends the
//     repeated START when the last byte is out.
//   - Too late for that, the controller has sent STOP, and what follows is a new transfer.
//     The transaction is then `late`, and missed_restarts() counts it, unless
//     bsc_config::restart_may_become_stop_start allows it. It shows in one of two ways:
//     DONE is set before the START was queued, and the next segment is not sent; or DONE
//     and TA are both set on the queued segment (the START was queued while the STOP went
//     out), which runs to its end, for stopping it could leave a device holding SDA.
//     A queued segment that ended before any poll saw it under way without DONE cannot be
//     told from the second: `late` as well.
//   - A read segment's bytes are taken from the FIFO while RXD is set; a read segment
//     must be the last (the block cannot queue a START behind a read: unsupported).
//   - DONE ends the transaction: every byte moved and none left in a FIFO is success,
//     anything less is fault.
// Interrupts (the last template argument, off by default). C is written once a segment (a
// second write of it could start a transfer), with INTD (DONE) and, for a write, INTT
// (TXW: the FIFO under a quarter full with bytes of the segment still to come) or, for a
// read, INTR (RXR: three quarters full). All are levels poll() clears: by filling, by
// draining, by writing DONE, or by C = CLEAR at the transaction's end. Nothing interrupts
// when a write segment's last byte leaves the FIFO, which is when the next segment's START
// must be queued, so next_due() is then the middle of that byte's time on the wire,
// worked out from DLEN: about four and a half SCL clocks (11 us at 400 kHz) either way. A
// composition that polls later than that can miss the restart, as a late polled one does.
// It polls the driver when the line fires, re-arms the line afterwards, and disables it
// before it destroys the driver. The bound stays: with its interrupts lost, a transfer
// that the FIFO holds completes there (one with a repeated START can be `late`), and a
// longer one is timeout.
// Failures:
//   ERR (a NACK) and CLKT (a stretch past TOUT) end it, then C = CLEAR and the status
//   cleared. DLEN tells which byte: the model reads it as decremented when a byte leaves
//   the FIFO for the wire (see "Known hazards" in the README for what is assumed). ERR
//   with no byte of the segment taken is nack_address, with k taken nack_data at byte
//   k - 1. ERR after a repeated START was queued is placed by DLEN: when it still reads
//   0 with the new segment's bytes unsent (or none of a read taken), the new segment never
//   began, and it is the last byte of the segment before that was refused (nack_data
//   there; clock_stretch_timeout for CLKT); otherwise the new segment's byte as above.
//   No progress by the transaction's bound (twice its bus time, plus the stretch bound
//   and a slack) is timeout: C = CLEAR stops the controller.
// The lines (the last argument, bsc_lines.hpp; none by default). The block does not sense
// them: with SCL held low a transaction ends as clock_stretch_timeout, with SDA held low as a
// success whose bytes are 0. A controller that is given its lines looks at them before a
// transaction's START and after the STOP of one that succeeded. A low line is looked at again
// for one clock's time, for its slow rise; then it is bus_stuck, with `transferred` 0. A line
// that was held and let go within a transaction is not seen.
// Not offered: 10-bit addresses (unsupported in attach), arbitration (the block is the
// only controller and does not detect another), bus recovery (it cannot drive the lines
// alone), stopping a transaction mid-way on cancel (it finishes; the contract allows it).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>
#include <utility>
#include <vtr/bcm2835/bsc_lines.hpp> // IWYU pragma: export
#include <vtr/bcm2835/bsc_regs.hpp>  // IWYU pragma: export
#include <vtr/i2c/i2c.hpp>
#include <vtr/io/op_queue.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/time/time.hpp>

namespace vtr::bcm2835 {

struct bsc_config {
  std::uint32_t core_hz = 0;      // required: the core clock feeding the block
  std::uint32_t max_hz = 400'000; // the bus's highest rate (its pull-ups, its devices)
  time::duration stretch_bound = time::milliseconds(25); // CLKT (SMBus's tTIMEOUT)
  time::duration slack = time::milliseconds(2);          // added to each transaction's bound
  // Every device on the bus accepts STOP and START where a transaction asks for a repeated
  // START. Without it a transaction whose START comes too late is `late`. With it the
  // transaction goes on and succeeds, and on a chip that drops its register pointer at STOP
  // (or on a bus with another master) the bytes read are another register's, reported as a
  // success. An EEPROM keeps its pointer; read the chip's datasheet for others.
  bool restart_may_become_stop_start = false;
};

namespace detail {
struct bsc_params {
  i2c::device_config config{};
  std::uint32_t cdiv = 0;
  i2c::message msg{};
};
struct bsc_payload {
  bsc_params p{};
  bool cancel = false;
  std::uint32_t transferred = 0;
};
// When an interrupt-driven controller must look for a write segment's end; a polled one
// holds nothing.
struct bsc_wake {
  time::instant at = time::instant::max();
};
struct bsc_no_wake {};
} // namespace detail

template <regs::bus B, time::clock Clock, std::size_t Depth = 8, std::size_t Devices = 8,
          bool Interrupts = false, class Lines = no_lines>
class bsc {
  using queue_type = io::op_queue<detail::bsc_payload, Depth>;
  using slot = typename queue_type::slot;
  using watch = detail::bsc_moment;

public:
  static constexpr std::size_t queue_depth = Depth;

  struct transfer_ops {
    using backend_type = bsc;
    using table_type = typename queue_type::table_type;
    using params_type = detail::bsc_params;
    using result_type = i2c::completion;
    static table_type& table(bsc& c) noexcept { return c.q_.table(); }
    static io::result<bool> submit(bsc& c, slot& s, const params_type& p) noexcept;
    static void cancel(bsc&, slot& s) noexcept { s.payload.cancel = true; }
    static result_type finish(bsc&, slot& s) noexcept;
    static result_type fail(io::error e, vtr::lease&& bytes) noexcept;
  };

  // One address on this controller.
  class device {
  public:
    device() noexcept = default;
    device(device&& o) noexcept : c_(std::exchange(o.c_, nullptr)), cfg_(o.cfg_), cdiv_(o.cdiv_) {}
    device& operator=(device&& o) noexcept;
    device(const device&) = delete;
    device& operator=(const device&) = delete;
    ~device() { reset(); }

    io::slot_awaiter<transfer_ops> transfer(vtr::lease bytes, const i2c::message& m,
                                            io::cancel_token t = {}) noexcept;
    [[nodiscard]] const i2c::device_config& config() const noexcept { return cfg_; }
    [[nodiscard]] std::uint32_t clock_hz() const noexcept;

  private:
    friend class bsc;
    device(bsc* c, const i2c::device_config& cfg, std::uint32_t cdiv) noexcept
        : c_(c), cfg_(cfg), cdiv_(cdiv) {}
    void reset() noexcept;
    bsc* c_ = nullptr;
    i2c::device_config cfg_{};
    std::uint32_t cdiv_ = 0;
  };
  using device_type = device;

  // `clock` outlives the controller. The block is left stopped: C = CLEAR, status cleared.
  bsc(B bus, Clock& clock, const bsc_config& cfg, Lines lines = {}) noexcept;
  bsc(const bsc&) = delete;
  bsc& operator=(const bsc&) = delete;

  // Binds an address: invalid_argument for a malformed one, unsupported for a 10-bit
  // address or a rate below core_hz / bsc_max_cdiv (or no core clock), in_use when bound.
  [[nodiscard]] i2c::result<device> attach(const i2c::device_config& cfg) noexcept;

  // --- io::event_source -----------------------------------------------------------------
  // Completes queued transactions that were canceled, moves the active one on and starts
  // the next. True if it completed one.
  bool poll() noexcept;
  // When poll() must run again at the latest: the active transaction's bound, or with
  // interrupts the time to queue a repeated START. At once while a queued transaction's
  // cancel waits for poll().
  [[nodiscard]] time::instant next_due() const noexcept;

  // --- observation ------------------------------------------------------------------------
  [[nodiscard]] std::size_t in_flight() const noexcept { return q_.in_flight(); }
  [[nodiscard]] const io::op_table_stats& table_stats() const noexcept;
  // Repeated STARTs that became STOP and START, or may have, because the controller had
  // finished the segment before the driver queued the next (poll() ran late, or QEMU, which
  // finishes a segment the moment its last byte is written). Each is a transaction that was
  // `late`; with restart_may_become_stop_start one that went on, unless no poll saw it.
  [[nodiscard]] std::uint64_t missed_restarts() const noexcept { return missed_restarts_; }
  [[nodiscard]] std::uint64_t timeouts() const noexcept { return timeouts_; }
  [[nodiscard]] B bus() const noexcept { return bus_; }

private:
  struct binding {
    i2c::address a{};
    bool used = false;
  };
  void unbind(i2c::address a) noexcept;

  std::uint32_t rd(std::uint32_t off) noexcept { return bus_.template read<std::uint32_t>(off); }
  void wr(std::uint32_t off, std::uint32_t v) noexcept;
  void stop_controller() noexcept;

  io::result<bool> submit(slot& s, const detail::bsc_params& p) noexcept;

  bool reading() const noexcept;
  std::uint32_t seg_len() const noexcept { return active_->payload.p.msg.segments[seg_].bytes; }
  bool last_segment() const noexcept { return seg_ + 1u == active_->payload.p.msg.count; }

  // Writes DLEN and C for segment seg_ (a START, or a repeated START while one is on).
  void start_segment() noexcept;

  // Interrupts: at `seen` the segment's bytes were all queued and `left` of them (at least
  // one) had not left the FIFO. The byte on the wire has at most 9 clocks to go, so the last
  // one begins in the 9 clocks before seen + 9 * left. Half a byte before that it is on the
  // wire, or the look comes early and the next one, half a byte on, finds it there: either
  // way half a byte or more is left to queue the START in.
  void wake_for_restart(time::instant seen, std::uint32_t left) noexcept;
  time::duration half_clocks(std::uint64_t n) const noexcept;

  bool start_next() noexcept;

  // With lines: whether both are high now. If not, step() looks at them for one clock's time.
  bool quiet_or_wait(watch when) noexcept;
  // The lines were low. True when they are high, or stayed low for too long.
  bool look_again() noexcept;

  // Sets the block up for the active transaction, and starts its first segment.
  void begin() noexcept;

  // Moves the active transaction on. True when it completed or moved to another segment
  // (poll() steps again); false when it waits on the bus.
  bool step() noexcept;

  // A repeated START was missed: `late` after the `moved` bytes before it.
  bool missed(std::uint32_t moved) noexcept;

  // The bound passed with the transaction unfinished: timeout, the controller stopped.
  bool check_deadline() noexcept;

  // Bytes of a write segment put in the FIFO that DLEN says have not left it.
  std::uint32_t unsent() noexcept;

  void drain(std::span<std::byte> buf) noexcept;

  // Segment seg_ + 1 starts: as a repeated START queued behind this one (`chained`), or
  // as a new transfer after the controller sent STOP.
  void next_segment(bool chained) noexcept;

  // ERR or CLKT: which byte, and which failure (see the top of this file).
  bool fail(std::uint32_t st) noexcept;

  bool complete(std::uint32_t transferred, i2c::error e) noexcept;

  B bus_;
  Clock* clock_;
  bsc_config cfg_;
  queue_type q_;
  std::array<binding, Devices> bound_{};
  slot* active_ = nullptr;
  io::op_id active_id_{};
  time::instant deadline_{};
  [[no_unique_address]] std::conditional_t<Interrupts, detail::bsc_wake, detail::bsc_no_wake> wake_;
  [[no_unique_address]] detail::bsc_watch<Lines> watch_;
  std::uint8_t seg_ = 0;
  std::uint32_t at_ = 0, pos_ = 0; // the segment's offset in the buffer; its bytes moved
  bool chained_ = false;           // seg_ began as a repeated START queued behind seg_ - 1
  bool in_time_ = false;           // and it is known that no STOP came between them
  bool late_ = false;              // a STOP did, and the transaction is to be `late`
  std::uint64_t missed_restarts_ = 0, timeouts_ = 0;
};

} // namespace vtr::bcm2835

#include <vtr/bcm2835/detail/bsc_impl.hpp> // IWYU pragma: export
