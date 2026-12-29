// The computer on your desk in the part of a device, as net::machine takes it (net::board,
// decision 0261), so that a device's program runs before there is a device:
//
//   desk::board board("tap0"); // the device has another board; the rest stays
//   net::machine net(board, {.hostname = "plant"});
//   net::run(net, [&](auto& on) { return tell_how_dry(on, board.off()); });
//
// The network is Linux, at the other end of the TAP device tap0 (network_card.hpp), with
// whatever Linux connects it to. `off()` is requested by Ctrl-C: the device is switched off.
//
// board takes the signals of Ctrl-C and `kill` for the process (ctrl_c.hpp). plain_board is the
// same without them, for a program that has its own way to end.
#pragma once

#include <cstdio>
#include <string_view>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/crypto/cpu_features.hpp>
#include <vtr/desk/ctrl_c.hpp>
#include <vtr/desk/error.hpp>
#include <vtr/desk/network_card.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/random/getrandom.hpp>
#include <vtr/time/time.hpp>
#include <vtr/uring/ring.hpp>

namespace vtr::desk {

// A line for the person at the computer, on stderr.
inline void print_on_stderr(std::string_view line) noexcept {
  std::fprintf(stderr, "%.*s\n", static_cast<int>(line.size()), line.data());
}

// What a program may set of its board.
struct board_options {
  io::mac_address mac{}; // as card_options::mac
  // Where the lines of the board and of net::machine::tell go; null for nowhere.
  void (*print)(std::string_view line) noexcept = &print_on_stderr;
};

class plain_board;

// The board's card, as net::machine keeps it: a handle, which can be moved. One at a time, and the
// board outlives it.
class board_card {
public:
  explicit board_card(plain_board& on) noexcept;
  board_card(board_card&& other) noexcept
      : board_(std::exchange(other.board_, nullptr)), card_(other.card_) {}
  board_card& operator=(board_card&&) = delete;
  ~board_card();

  // --- network_card's --------------------------------------------------------------------
  [[nodiscard]] network_card::receive_awaiter receive(lease buffer,
                                                      io::cancel_token stop = {}) noexcept {
    return card_->receive(std::move(buffer), stop);
  }
  io::outcome<void> try_transmit(lease frame) { return card_->try_transmit(std::move(frame)); }
  [[nodiscard]] io::mac_address mac() const noexcept { return card_->mac(); }
  [[nodiscard]] io::packet_capabilities capabilities() const noexcept {
    return card_->capabilities();
  }
  [[nodiscard]] bool link_up() const noexcept { return card_->link_up(); }
  std::optional<bool> link_changed() noexcept { return card_->link_changed(); }
  [[nodiscard]] static constexpr bool ready() noexcept { return network_card::ready(); }

  // net::knowing_card: this computer's processor, as net-linux tells it.
  [[nodiscard]] static crypto::cpu_features crypto_features() noexcept;

private:
  plain_board* board_; // null once this was moved from
  network_card* card_;
};
static_assert(io::packet_device<board_card> && io::link_device<board_card>);

// The computer without its signals. Made before the machine, and destroyed after it; stays where
// it is.
class plain_board {
public:
  using card_type = board_card;

  // Throws: `io_failure` (desk::error::no_ring) where Linux gives no io_uring; what network_card
  // throws.
  explicit plain_board(std::string_view device, const board_options& options = {})
      : print_(options.print), ring_(),
        card_(started(ring_), device, {.mac = options.mac, .tell = &tell_for, .teller = this}) {}
  plain_board(const plain_board&) = delete;
  plain_board& operator=(const plain_board&) = delete;

  // The network's card, for its counts and for why there is no device.
  [[nodiscard]] const network_card& card() const noexcept { return card_; }
  // The ring that all of this turns on, for a file or a socket of Linux's own beside the device.
  [[nodiscard]] uring::ring& ring() noexcept { return ring_; }
  // Nobody switches this board off.
  [[nodiscard]] static io::cancel_token off() noexcept { return {}; }

  // --- net::board ------------------------------------------------------------------------
  [[nodiscard]] exec::executor& loop() noexcept { return loop_; }
  [[nodiscard]] random::getrandom_source& entropy() noexcept { return entropy_; }
  // Panics while the last one lives.
  [[nodiscard]] board_card make_card(buffer_pool& /*frames*/) noexcept { return board_card(*this); }
  bool poll() noexcept { return ring_.poll(); }
  void wait(time::instant deadline) noexcept { ring_.wait(deadline); }
  void tell(std::string_view line) noexcept {
    if (print_ != nullptr)
      print_(line);
  }

private:
  friend class board_card;
  static uring::ring& started(uring::ring& ring) {
    if (!ring.init())
      vtr::raise<vtr::io_failure>(error::no_ring);
    return ring;
  }
  static void tell_for(void* self, std::string_view line) noexcept {
    static_cast<plain_board*>(self)->tell(line);
  }

  void (*print_)(std::string_view) noexcept;
  uring::ring ring_;
  uring::monotonic_clock clock_;
  exec::executor loop_{time::clock_ref(clock_)};
  random::getrandom_source entropy_;
  network_card card_;
  bool lent_ = false; // there is a board_card
};

// The computer, with Ctrl-C as the switch of the device.
class board : public plain_board {
public:
  // Throws: as plain_board and ctrl_c.
  explicit board(std::string_view device, const board_options& options = {})
      : plain_board(device, options), switch_(ring()) {}

  // Requested by the first Ctrl-C or `kill`. A second one ends the process.
  [[nodiscard]] io::cancel_token off() noexcept { return switch_.token(); }

private:
  ctrl_c switch_;
};

inline board_card::board_card(plain_board& on) noexcept : board_(&on), card_(&on.card_) {
  if (std::exchange(on.lent_, true))
    vtr::panic("desk::board: a second network on it while the first lives");
}
inline board_card::~board_card() {
  if (board_ != nullptr)
    board_->lent_ = false;
}

} // namespace vtr::desk
