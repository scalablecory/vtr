// The bodies of what devicetree.hpp and board.hpp declare for questions about the whole
// board. Included by devicetree.hpp, at its end.
#pragma once

#include <algorithm>
#include <vtr/devicetree/board.hpp>

namespace vtr::devicetree {

namespace detail {
// Where usable_memory reports each piece and window that it looks at: to nobody.
struct no_steps {
  constexpr void operator()() const noexcept {}
};
// `piece` without what lies past the last address. An end that is 2^64 loses one byte.
constexpr memory within_64_bits(memory piece) noexcept {
  return {piece.address, std::min(piece.size, ~std::uint64_t{0} - piece.address)};
}
// Whether `found` has this name, whatever unit address stands behind it.
constexpr bool named(const node& found, std::string_view name) noexcept {
  return found.name().substr(0, found.name().find('@')) == name;
}
} // namespace detail

inline node_range blob::nodes(selection which) const noexcept {
  return {root_, which, true, std::nullopt};
}
inline node_range blob::compatible(std::string_view name, selection which) const noexcept {
  return {root_, which, true, name};
}

inline void memory_range::iterator::open() noexcept {
  index_ = 0;
  now_ = {};
  reg_.reset();
  if (bank_ != std::default_sentinel && (*bank_).text("device_type") == "memory")
    reg_ = (*bank_).find("reg");
}

inline void memory_range::iterator::settle() noexcept {
  while (bank_ != std::default_sentinel) {
    for (; reg_; ++index_) {
      const auto entry = (*bank_).reg_in(*reg_, index_);
      if (!entry)
        break;
      if (entry->size != 0) {
        now_ = {entry->address, entry->size};
        return;
      }
    }
    ++bank_;
    open();
  }
}

template <std::size_t Room>
template <class Step>
bool memory_pieces<Room>::add(memory more, Step& step) noexcept {
  more = detail::within_64_bits(more);
  if (more.size == 0)
    return true;
  std::size_t from = 0;
  while (from < count_ && pieces_[from].end() < more.address)
    step(), ++from;
  std::size_t to = from; // what `more` overlaps or touches becomes a part of it
  std::uint64_t end = more.end();
  while (to < count_ && pieces_[to].address <= end) {
    step();
    more.address = std::min(more.address, pieces_[to].address);
    end = std::max(end, pieces_[to].end());
    ++to;
  }
  memory* const pieces = pieces_.data();
  if (from == to) {
    if (count_ == Room)
      return false;
    std::copy_backward(pieces + from, pieces + count_, pieces + count_ + 1);
    ++count_;
  } else {
    std::copy(pieces + to, pieces + count_, pieces + from + 1);
    count_ -= to - from - 1;
  }
  pieces_[from] = {more.address, end - more.address};
  return true;
}

template <std::size_t Room>
template <class Step>
bool memory_pieces<Room>::remove(memory taken, Step& step) noexcept {
  taken = detail::within_64_bits(taken);
  if (taken.size == 0)
    return true;
  std::size_t kept = 0; // the pieces before it are done
  std::size_t at = 0;
  for (; at < count_; ++at) {
    const memory piece = pieces_[at];
    if (piece.address >= taken.end())
      break;
    step();
    const bool below = piece.address < taken.address;
    const bool above = piece.end() > taken.end();
    if (piece.end() <= taken.address) {
      pieces_[kept++] = piece;
    } else if (below && above) { // the only piece that it touches
      if (count_ == Room)
        return false;
      std::copy_backward(pieces_.data() + at + 1, pieces_.data() + count_,
                         pieces_.data() + count_ + 1);
      ++count_;
      pieces_[at] = {piece.address, taken.address - piece.address};
      pieces_[at + 1] = {taken.end(), piece.end() - taken.end()};
      return true;
    } else if (below) {
      pieces_[kept++] = {piece.address, taken.address - piece.address};
    } else if (above) {
      pieces_[kept++] = {taken.end(), piece.end() - taken.end()};
    }
  }
  if (kept != at) {
    std::copy(pieces_.data() + at, pieces_.data() + count_, pieces_.data() + kept);
    count_ -= at - kept;
  }
  return true;
}

inline std::expected<blob, error> blob::at(const std::byte* address, std::size_t limit) noexcept {
  if (address == nullptr || reinterpret_cast<std::uintptr_t>(address) % 8 != 0)
    return std::unexpected(error::bad_magic);
  return parse({address, limit}); // which looks only at as many as the header says
}

inline memory_range blob::memory() const noexcept { return memory_range(root_); }

template <std::size_t Room, class Step>
std::expected<memory_pieces<Room>, memory_error>
blob::usable_memory(std::span<const devicetree::memory> also, Step step) const noexcept {
  std::expected<memory_pieces<Room>, memory_error> left;
  for (const auto bank : memory())
    if (!left->add(bank, step))
      return std::unexpected(memory_error::too_many);
  for (std::size_t index = 0; const auto kept = reservation(index); ++index)
    if (!left->remove({kept->address, kept->size}, step))
      return std::unexpected(memory_error::too_many);
  for (const auto& mine : also)
    if (!left->remove(mine, step))
      return std::unexpected(memory_error::too_many);

  for (const node area : root_.children(every)) {
    if (!detail::named(area, "reserved-memory"))
      continue;
    // Read once and for all: each range() goes through the node's properties again.
    std::array<range_entry, Room> windows;
    std::size_t count = 0;
    while (const auto window = area.range(count)) {
      if (count == Room)
        return std::unexpected(memory_error::too_many);
      windows[count++] = *window;
    }
    for (const node child : area.children(every)) {
      const auto reg = child.find("reg");
      if (!reg)
        continue; // asks for memory by its size alone, and has none yet
      const unsigned address = child.parent_address_cells(), size = child.parent_size_cells();
      if (address == 0 || address > 2 || size == 0 || size > 2 ||
          reg->value.size() % (4 * (address + size)) != 0)
        return std::unexpected(memory_error::bad_reservation);
      for (std::size_t index = 0; const auto entry = child.reg_in(*reg, index); ++index) {
        devicetree::memory kept{entry->address, entry->size};
        for (const range_entry& window : std::span(windows).first(count)) {
          step();
          const std::uint64_t into = kept.address - window.child;
          if (kept.address >= window.child && into < window.size &&
              kept.size <= window.size - into) {
            kept.address = window.parent + into;
            break; // if none has it, it is taken as it is written
          }
        }
        if (!left->remove(kept, step))
          return std::unexpected(memory_error::too_many);
      }
    }
  }
  return left;
}

inline cpu_list blob::cpus(std::span<cpu> out) const noexcept {
  cpu_list found{out.first(0), true};
  const auto all = find_path("/cpus");
  if (!all)
    return found;
  const std::string_view method = all->text("enable-method");
  std::size_t count = 0;
  for (const node core : all->children(every)) {
    if (core.text("device_type") != "cpu" && !detail::named(core, "cpu"))
      continue;
    const auto reg = core.find("reg");
    if (!reg || !core.reg_in(*reg, 0)) {
      found.complete = false;
      continue;
    }
    for (std::size_t index = 0; const auto entry = core.reg_in(*reg, index); ++index) {
      const auto same = [&](const cpu& listed) { return listed.id == entry->address; };
      if (std::ranges::any_of(out.first(count), same))
        continue;
      if (count == out.size())
        return {out.first(count), false};
      cpu& next = out[count++];
      next = {.node = core, .id = entry->address};
      if (core.in_use())
        next.state = cpu_state::in_use;
      else if (core.text("status") == "disabled")
        next.state = cpu_state::waiting;
      next.method = core.text("enable-method");
      if (next.method.empty())
        next.method = method;
      if (const auto release = core.find("cpu-release-addr"))
        next.release = release->number(0, release->cells() == 1 ? 1 : 2);
    }
  }
  found.listed = out.first(count);
  return found;
}

inline std::optional<console_port> blob::console() const noexcept {
  const auto chosen = find_path("/chosen");
  const std::string_view path = chosen ? chosen->text("stdout-path") : std::string_view{};
  const auto port = path.empty() ? std::nullopt : resolve(path);
  if (!port)
    return std::nullopt;
  const std::size_t colon = path.find(':');
  return console_port{*port, colon == path.npos ? std::string_view{} : path.substr(colon + 1)};
}

inline memory blob::where() const noexcept {
  return {reinterpret_cast<std::uintptr_t>(start_), detail::be32(start_ + 4)};
}

} // namespace vtr::devicetree
