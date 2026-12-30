// The adapter of a machine on Hyper-V, as net::machine takes its card (decision 0269): a handle to
// the kept_adapter that lies in the board, which can be moved. board.hpp makes it.
#pragma once

#include <atomic>
#include <optional>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/crypto/cpu_features.hpp>
#include <vtr/hyperv/kept_adapter.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/packet.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/x86_64/crypto_features.hpp>

namespace vtr::hyperv {

// One at a time for a board, which outlives it. When it ends, the frames that it was given to send
// are back in their pool: it waits a second for the host to send them, and then the board leaves
// the bus, so that the host forgets them. A host that keeps them even so ends the program with a
// panic: the pool's memory is about to go to somebody else.
class network_adapter {
public:
  static constexpr bool mac_may_change = true; // net::changing_card: the next adapter's is another

  // What its board does for it. One for each kind of board, which lives as long as the program.
  struct board_calls {
    // Gets the frames back, when the handle ends.
    void (*let_go)(void* board, buffer_pool& frames) noexcept;
    // Tells the person at the machine what is new about the adapter, when the network looks.
    void (*tell_news)(void* board) noexcept;
  };

  // For a board. `frames`: whose buffers the frames have, and nobody else's when this ends.
  network_adapter(kept_adapter& adapter, buffer_pool& frames, void* board,
                  const board_calls& calls) noexcept
      : adapter_(&adapter), frames_(&frames), board_(board), calls_(&calls) {}
  network_adapter(network_adapter&& other) noexcept
      : adapter_(other.adapter_), frames_(std::exchange(other.frames_, nullptr)),
        board_(other.board_), calls_(other.calls_) {}
  network_adapter& operator=(network_adapter&&) = delete;
  ~network_adapter() {
    if (frames_ != nullptr)
      calls_->let_go(board_, *frames_);
  }

  // --- io::packet_device and io::link_device: kept_adapter's ---------------------------------
  [[nodiscard]] kept_adapter::receive_awaiter receive(lease buffer,
                                                      io::cancel_token stop = {}) noexcept {
    return adapter_->receive(std::move(buffer), stop);
  }
  io::outcome<void> try_transmit(lease frame) { return adapter_->try_transmit(std::move(frame)); }
  [[nodiscard]] std::size_t tx_places() const noexcept { return adapter_->tx_places(); }
  [[nodiscard]] std::size_t tx_in_flight() const noexcept { return adapter_->tx_in_flight(); }
  [[nodiscard]] io::mac_address mac() const noexcept { return adapter_->mac(); }
  [[nodiscard]] io::packet_capabilities capabilities() const noexcept {
    return adapter_->capabilities();
  }
  [[nodiscard]] bool link_up() const noexcept { return adapter_->link_up(); }
  // It also has the board tell why there is no network.
  std::optional<bool> link_changed() noexcept {
    calls_->tell_news(board_);
    return adapter_->link_changed();
  }
  [[nodiscard]] bool ready() const noexcept { return adapter_->ready(); }

  // Why there is no network, for the person who runs the program.
  [[nodiscard]] const char* why_gone() const noexcept { return adapter_->why_gone(); }

  // net::knowing_card: what the virtual machine's processor has for AES-GCM. The first call asks it
  // and the others read what is kept. In one byte, since an image makes a static object without a
  // lock: cores that come at once each ask, and keep the same.
  [[nodiscard]] static crypto::cpu_features crypto_features() noexcept {
    constexpr unsigned char asked = 1, aes = 2, clmul = 4;
    static constinit std::atomic<unsigned char> kept{0};
    unsigned char it = kept.load(std::memory_order_relaxed);
    if (it == 0) {
      const crypto::cpu_features has = x86_64::crypto_features();
      it = static_cast<unsigned char>(asked | (has.aes ? aes : 0) | (has.clmul ? clmul : 0));
      kept.store(it, std::memory_order_relaxed);
    }
    return {.aes = (it & aes) != 0, .clmul = (it & clmul) != 0};
  }

private:
  kept_adapter* adapter_;
  buffer_pool* frames_; // null once this was moved from
  void* board_;
  const board_calls* calls_;
};
static_assert(io::packet_device<network_adapter> && io::link_device<network_adapter>);

} // namespace vtr::hyperv
