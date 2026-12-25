// What a tree says of the whole board: its memory, its processors, its console. The types
// that blob::memory, usable_memory, cpus and console give. Included by devicetree.hpp, at
// its end; the bodies are in detail/board_impl.hpp. Included first, it includes devicetree.hpp
// at its own end: the bodies need both.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/devicetree/node.hpp>
#include <vtr/devicetree/node_range.hpp>

namespace vtr::devicetree {

// A piece of memory, in the processor's addresses.
struct memory {
  std::uint64_t address = 0, size = 0;

  // The first address behind it: 0 for a piece that ends where 64 bits do.
  [[nodiscard]] constexpr std::uint64_t end() const noexcept { return address + size; }
  friend bool operator==(const memory&, const memory&) = default;
};

// The memory that the board has, as the tree lists it; blob::memory gives it.
class memory_range {
public:
  // At one piece, or at the end. Forward only.
  class iterator {
  public:
    using value_type = memory;
    using difference_type = std::ptrdiff_t;

    iterator() = default;
    [[nodiscard]] memory operator*() const noexcept { return now_; }
    iterator& operator++() noexcept {
      ++index_;
      settle();
      return *this;
    }
    iterator operator++(int) noexcept {
      const iterator old = *this;
      ++*this;
      return old;
    }
    friend bool operator==(const iterator& a, const iterator& b) noexcept {
      return a.bank_ == b.bank_ && a.index_ == b.index_;
    }
    friend bool operator==(const iterator& here, std::default_sentinel_t end) noexcept {
      return here.bank_ == end;
    }

  private:
    friend class memory_range;
    explicit iterator(node_range::iterator first) noexcept : bank_(first) {
      open();
      settle();
    }
    void open() noexcept;   // reads bank_'s `reg`, if it is memory
    void settle() noexcept; // goes on to the next piece that is not empty

    node_range::iterator bank_;   // the root's child that is looked at
    std::optional<property> reg_; // of bank_; none if that is no memory
    std::size_t index_ = 0;       // of the entry in reg_
    memory now_;                  // that entry
  };

  [[nodiscard]] iterator begin() const noexcept {
    return iterator(root_.children(selection::in_use).begin());
  }
  [[nodiscard]] static std::default_sentinel_t end() noexcept { return {}; }

private:
  friend class blob;
  explicit memory_range(const node& root) noexcept : root_(root) {}
  node root_;
};

// Why blob::usable_memory does not answer. A type of its own, so that a program that only
// reads a tree does not carry these texts.
enum class memory_error : std::uint8_t {
  too_many,        // more pieces, or windows of /reserved-memory, than there is room for
  bad_reservation, // a reservation whose address and size cannot be read
};

// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(memory_error why) noexcept {
  switch (why) {
  case memory_error::too_many:
    return "the free memory is in more pieces than this program has room for";
  case memory_error::bad_reservation:
    return "the device tree keeps memory back, but not in a form that says which";
  }
  return "unknown error";
}

// At most `Room` pieces of memory in the order of their addresses. No two overlap or touch.
template <std::size_t Room>
class memory_pieces {
public:
  [[nodiscard]] const memory* begin() const noexcept { return pieces_.data(); }
  [[nodiscard]] const memory* end() const noexcept { return pieces_.data() + count_; }
  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] bool empty() const noexcept { return count_ == 0; }

private:
  friend class blob;
  // Both look at each piece once at the most and call `step` for it; false if there would
  // be more than Room, and then the pieces are of no use.
  template <class Step>
  [[nodiscard]] bool add(memory more, Step& step) noexcept;
  template <class Step>
  [[nodiscard]] bool remove(memory taken, Step& step) noexcept;

  std::array<memory, Room> pieces_{};
  std::size_t count_ = 0;
};

// Whether a processor may be used, as its `status` says.
enum class cpu_state : std::uint8_t {
  in_use,   // okay, or no status. It runs, or its `method` starts it: the tree does not
            // say which of its processors runs the program that reads it
  waiting,  // disabled: it does not run, and its `method` starts it if it has one
  unusable, // failed, or kept by the firmware
};

// `state` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(cpu_state state) noexcept {
  switch (state) {
  case cpu_state::in_use:
    return "can be used";
  case cpu_state::waiting:
    return "not running yet";
  case cpu_state::unusable:
    return "failed, or kept by the firmware";
  }
  return "unknown";
}

// One processor: a node may stand for several (hardware threads), one for each `reg` entry.
struct cpu {
  devicetree::node node;
  std::uint64_t id = 0; // what starts it: on Arm its MPIDR, on RISC-V its hart
  cpu_state state = cpu_state::unusable;
  std::string_view method{};              // `enable-method`, its own or /cpus'; or empty
  std::optional<std::uint64_t> release{}; // `cpu-release-addr`, where a spin table waits
};

// What blob::cpus found.
struct cpu_list {
  std::span<cpu> listed; // the front of the caller's array
  // Whether these are all: false if the array was too small, or if a processor's node does
  // not say its number.
  bool complete = true;
};

// The console, as /chosen names it.
struct console_port {
  devicetree::node node;
  std::string_view options; // behind the colon, "115200n8"; or empty
};

} // namespace vtr::devicetree

#include <vtr/devicetree/devicetree.hpp> // IWYU pragma: keep
