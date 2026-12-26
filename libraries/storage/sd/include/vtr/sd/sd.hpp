// The SD memory card protocol's shared vocabulary (decision 0080): commands and their
// response types, the card status bits (R1), the OCR, CID and CSD registers, the request a
// host controller carries out, and the host-controller concept a controller driver
// (hal/sdhci, the simulated host in testing/) implements. Written from the SD Physical
// Layer Simplified Specification, version 9.10 (sections cited by number).
//
// A request is one command, and with a data command its data blocks, owned by its submitter
// until it completes:
//  - `cmd`: the index, the argument and the response type the card answers with (4.9);
//  - `data`: none, read (the blocks are appended to the lease's spare region, which must
//    hold blocks * block_size bytes) or write (the lease's active region, exactly
//    blocks * block_size bytes, is sent);
//  - `response`: the response's content: for 48-bit responses (R1, R1b, R3, R6, R7)
//    response[0] holds the 32 bits after the command index; for R2 (136 bits) response[0]
//    to [3] hold register bits [31:0] to [127:96] of the CID or CSD, bits [7:0] (CRC and
//    end bit) zero, as the register tables number them.
// `status` is success or the error:
//  - timed_out: the card did not answer the command, or the data did not come (a command
//    or data timeout: the card is not there, or not in a state that answers);
//  - io_failure: a CRC, end-bit or index error on the response or the data, or a
//    controller error;
//  - not_connected: no card in the slot;
//  - invalid_argument: a request the controller cannot carry out (sizes, alignment);
//  - canceled: `token` was canceled (the controller stopped the command and no longer
//    touches the buffer); closed: the controller shut down.
// The lease comes back in `buffer` with every completion; after a read its active region
// grew by the bytes that came (all of them on success).
//
// submit(r) never completes inline: the controller calls `r.on_complete(r)` from its
// poll(), after which it no longer touches `r`. A controller runs one request at a time
// (the bus is one command line); others wait in submission order. Cancellation is noticed
// by the controller at its next poll: the request is stopped and completed with canceled.
// After a data command that ended early, the card may still be sending or receiving: the
// card driver (card.hpp) sends STOP_TRANSMISSION.
#pragma once

#include <array>
#include <concepts>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/intrusive.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>

namespace vtr::sd {

// --- commands (4.7.4) -------------------------------------------------------------------

enum class response_type : std::uint8_t { none, r1, r1b, r2, r3, r6, r7 };

struct command {
  std::uint8_t index = 0;
  std::uint32_t argument = 0;
  response_type response = response_type::none;
};

namespace cmd {
inline constexpr std::uint8_t go_idle_state = 0;
inline constexpr std::uint8_t all_send_cid = 2;
inline constexpr std::uint8_t send_relative_addr = 3;
inline constexpr std::uint8_t switch_func = 6;
inline constexpr std::uint8_t select_card = 7;
inline constexpr std::uint8_t send_if_cond = 8;
inline constexpr std::uint8_t send_csd = 9;
inline constexpr std::uint8_t send_cid = 10;
inline constexpr std::uint8_t stop_transmission = 12;
inline constexpr std::uint8_t send_status = 13;
inline constexpr std::uint8_t set_blocklen = 16;
inline constexpr std::uint8_t read_single_block = 17;
inline constexpr std::uint8_t read_multiple_block = 18;
inline constexpr std::uint8_t write_block = 24;
inline constexpr std::uint8_t write_multiple_block = 25;
inline constexpr std::uint8_t app_cmd = 55;
// Application commands (after APP_CMD).
inline constexpr std::uint8_t set_bus_width = 6;
inline constexpr std::uint8_t sd_send_op_cond = 41;
} // namespace cmd

// SEND_IF_COND's argument (4.3.13): 2.7-3.6 V and the check pattern 0xAA, echoed in R7.
inline constexpr std::uint32_t if_cond_argument = 0x1aa;

// --- card status, R1 (4.10.1) -------------------------------------------------------------

namespace status {
inline constexpr std::uint32_t out_of_range = 1u << 31;
inline constexpr std::uint32_t address_error = 1u << 30;
inline constexpr std::uint32_t block_len_error = 1u << 29;
inline constexpr std::uint32_t erase_seq_error = 1u << 28;
inline constexpr std::uint32_t erase_param = 1u << 27;
inline constexpr std::uint32_t wp_violation = 1u << 26;
inline constexpr std::uint32_t card_is_locked = 1u << 25;
inline constexpr std::uint32_t lock_unlock_failed = 1u << 24;
inline constexpr std::uint32_t com_crc_error = 1u << 23;
inline constexpr std::uint32_t illegal_command = 1u << 22;
inline constexpr std::uint32_t card_ecc_failed = 1u << 21;
inline constexpr std::uint32_t cc_error = 1u << 20;
inline constexpr std::uint32_t error = 1u << 19;
inline constexpr std::uint32_t csd_overwrite = 1u << 16;
inline constexpr std::uint32_t wp_erase_skip = 1u << 15;
inline constexpr std::uint32_t ready_for_data = 1u << 8;
inline constexpr std::uint32_t app_cmd = 1u << 5;
inline constexpr std::uint32_t ake_seq_error = 1u << 3;
// The bits that report a failed command (every error bit but CARD_IS_LOCKED, a state).
inline constexpr std::uint32_t errors =
    out_of_range | address_error | block_len_error | erase_seq_error | erase_param | wp_violation |
    lock_unlock_failed | com_crc_error | illegal_command | card_ecc_failed | cc_error | error |
    csd_overwrite | wp_erase_skip | ake_seq_error;
} // namespace status

// CURRENT_STATE (4.10.1, bits 12:9).
enum class card_state : std::uint8_t {
  idle = 0,
  ready = 1,
  ident = 2,
  stby = 3,
  tran = 4,
  data = 5,
  rcv = 6,
  prg = 7,
  dis = 8
};
constexpr card_state state_of(std::uint32_t r1) noexcept {
  return static_cast<card_state>((r1 >> 9) & 0xf);
}

// --- OCR (5.1) ---------------------------------------------------------------------------

namespace ocr {
inline constexpr std::uint32_t busy = 1u << 31; // set: power-up done
inline constexpr std::uint32_t ccs = 1u << 30;  // card capacity status: SDHC or SDXC
inline constexpr std::uint32_t voltage_32_34 = (1u << 20) | (1u << 21);
inline constexpr std::uint32_t voltage_window = 0x00ff8000; // 2.7 to 3.6 V
} // namespace ocr

// --- CID and CSD (5.2, 5.3) --------------------------------------------------------------

// Bits [hi:lo] of a 128-bit register held as four words, word 0 the lowest.
constexpr std::uint32_t register_bits(const std::array<std::uint32_t, 4>& r, unsigned hi,
                                      unsigned lo) noexcept {
  std::uint32_t v = 0;
  for (unsigned b = hi + 1; b-- > lo;)
    v = (v << 1) | ((r[b / 32] >> (b % 32)) & 1u);
  return v;
}

struct csd_info {
  std::uint8_t structure = 0;     // 0: version 1.0 (SDSC); 1: version 2.0 (SDHC, SDXC)
  std::uint64_t capacity = 0;     // bytes
  std::uint32_t max_speed_hz = 0; // TRAN_SPEED
};

// The CSD's version, capacity and maximum clock (5.3.2, 5.3.3); nothing for a structure
// this driver does not know (3: SDUC) or a field out of its range.
constexpr std::optional<csd_info> parse_csd(const std::array<std::uint32_t, 4>& r) noexcept {
  csd_info c;
  c.structure = static_cast<std::uint8_t>(register_bits(r, 127, 126));
  // TRAN_SPEED: a rate unit (100 kbit/s to 100 Mbit/s) times a factor in tenths.
  const std::uint32_t speed = register_bits(r, 103, 96);
  constexpr std::uint32_t units[] = {100'000, 1'000'000, 10'000'000, 100'000'000};
  constexpr std::uint8_t tenths[] = {0, 10, 12, 13, 15, 20, 25, 30, 35, 40, 45, 50, 55, 60, 70, 80};
  if ((speed & 7) > 3 || tenths[(speed >> 3) & 0xf] == 0)
    return std::nullopt;
  c.max_speed_hz = units[speed & 7] / 10 * tenths[(speed >> 3) & 0xf];
  if (c.structure == 0) {
    const std::uint32_t c_size = register_bits(r, 73, 62);
    const std::uint32_t mult = register_bits(r, 49, 47);
    const std::uint32_t read_bl_len = register_bits(r, 83, 80);
    if (read_bl_len < 9 || read_bl_len > 11)
      return std::nullopt;
    c.capacity = std::uint64_t{c_size + 1} << (mult + 2 + read_bl_len);
  } else if (c.structure == 1) {
    const std::uint32_t c_size = register_bits(r, 69, 48);
    c.capacity = std::uint64_t{c_size + 1} * 512 * 1024;
  } else {
    return std::nullopt;
  }
  return c;
}

struct cid_info {
  std::uint8_t manufacturer = 0;
  char oem[3] = {};
  char product[6] = {};
  std::uint32_t serial = 0;
};
constexpr cid_info parse_cid(const std::array<std::uint32_t, 4>& r) noexcept {
  cid_info c;
  c.manufacturer = static_cast<std::uint8_t>(register_bits(r, 127, 120));
  c.oem[0] = static_cast<char>(register_bits(r, 119, 112));
  c.oem[1] = static_cast<char>(register_bits(r, 111, 104));
  for (unsigned i = 0; i < 5; ++i)
    c.product[i] = static_cast<char>(register_bits(r, 103 - 8 * i, 96 - 8 * i));
  c.serial = register_bits(r, 55, 24);
  return c;
}

// --- requests and the host controller ---------------------------------------------------

enum class data_direction : std::uint8_t { none, read, write };

struct request : list_hook {
  using complete_fn = void (*)(request&) noexcept;
  command cmd{};
  data_direction data = data_direction::none;
  std::uint32_t block_size = 512;
  std::uint32_t blocks = 0;
  vtr::lease buffer;
  io::cancel_token token;
  complete_fn on_complete = nullptr;
  void* context = nullptr; // the submitter's
  std::array<std::uint32_t, 4> response{};
  io::result<void> status{};
};

// The bytes a request's data stage moves.
constexpr std::uint64_t data_bytes(const request& r) noexcept {
  return r.data == data_direction::none ? 0 : std::uint64_t{r.blocks} * r.block_size;
}

// A host controller: takes requests and completes them from poll(); reports the card
// detect; sets the bus clock (returning the rate it set, at most `hz`) and width (1 or 4).
template <class H>
concept host_controller =
    requires(H& h, const H& ch, request& r, std::uint32_t hz, std::uint8_t width) {
      h.submit(r);
      { h.poll() } -> std::same_as<bool>;
      { ch.card_present() } -> std::same_as<bool>;
      { h.set_clock(hz) } -> std::same_as<io::result<std::uint32_t>>;
      { h.set_bus_width(width) } -> std::same_as<io::result<void>>;
    };

// A host controller that can also run the bus at high speed (high_speed.hpp).
// set_high_speed() changes the timing with the SD clock stopped: the next set_clock()
// starts it. A controller powers up, and init() leaves it, at default speed.
template <class H>
concept high_speed_host = host_controller<H> && requires(H& h, const H& ch, bool on) {
  { ch.has_high_speed() } -> std::same_as<bool>;
  { h.set_high_speed(on) } -> std::same_as<io::result<void>>;
};

// A host controller whose slot has a wire that tells of cards. card_sign() is 0 without a card, and
// with one a number that stays while that card does and is another for the next. Nothing: this slot
// does not have the wire after all.
template <class H>
concept detecting_host = host_controller<H> && requires(const H& ch) {
  { ch.card_sign() } -> std::same_as<std::optional<std::uint32_t>>;
};

// A host controller that can say how the lock switch of the card in its slot stands. The
// switch is a slide on the card's edge; the card does not know of it, so only a slot with a
// wire for it can tell, and nothing but the host keeps a locked card from being written.
template <class H>
concept lock_switch_host = host_controller<H> && requires(const H& ch) {
  { ch.write_protected() } -> std::same_as<bool>;
};

// The host H of a slot that has that wire, as its owner says: a card over obeys_lock<H> is
// read-only while it is locked (its geometry, and writes throw state_conflict (read_only)).
// Without the wire a controller may call every card locked, so a plain H is not asked.
template <lock_switch_host H>
class obeys_lock : public H {
public:
  using H::H;
  using asks_lock_switch = void; // what the card looks for
};

// Awaits one request the caller owns (it must stay where it is until the await ends).
// Destroying the coroutine before that panics: the controller has the request's address, and
// may still write to its buffer.
template <host_controller H>
class request_awaiter {
public:
  request_awaiter(H& h, request& r) noexcept : h_(&h), r_(&r) {}
  request_awaiter(const request_awaiter&) = delete;
  request_awaiter& operator=(const request_awaiter&) = delete;
  ~request_awaiter() {
    if (waiter_) [[unlikely]]
      abandoned();
  }
  bool await_ready() const noexcept { return false; }
  void await_suspend(std::coroutine_handle<> c) noexcept {
    waiter_ = c;
    r_->on_complete = &done;
    r_->context = this;
    h_->submit(*r_);
  }
  void await_resume() const noexcept {}

private:
  static void done(request& r) noexcept {
    std::exchange(static_cast<request_awaiter*>(r.context)->waiter_, {}).resume();
  }
  [[noreturn, gnu::cold, gnu::noinline]] static void abandoned() noexcept {
    vtr::panic("sd: a coroutine was destroyed while its request ran (cancel it, then await it)");
  }
  H* h_;
  request* r_;
  std::coroutine_handle<> waiter_{}; // from the await until the request has completed
};

template <host_controller H>
request_awaiter<H> submit(H& h, request& r) noexcept {
  return {h, r};
}

} // namespace vtr::sd
