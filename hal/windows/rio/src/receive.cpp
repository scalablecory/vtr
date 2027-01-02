#include "stream_state.hpp"

#include <algorithm>
#include <cstring>
#include <vtr/core/panic.hpp>
#include <vtr/rio/receive.hpp>

namespace vtr::rio::detail {

namespace {
constexpr std::uint32_t head = io::received_pieces::head_size;
constexpr std::uint32_t slot_size(std::uint32_t bytes) noexcept {
  constexpr auto unit = static_cast<std::uint32_t>(vtr::buffer_pool::alignment);
  return (bytes + head + unit - 1) / unit * unit;
}
} // namespace

// The stream's state with a receiving half of its own: of stream_state's, `receiving` is the
// memory that Windows fills, and the slot, the reader and `queued` are never used.
struct receive_state final : stream_state, io::receiving {
  registered_pool& slots;
  bool stands = false; // in the line for memory

  receive_state(engine& of, registered_pool& from, std::uint32_t most) noexcept
      : stream_state(of), io::receiving(of.owner().table().source()), slots(from) {
    most_unread = most;
  }

  void completed(std::uint64_t id, std::int32_t status, std::uint32_t bytes) noexcept override;
  bool run() noexcept override;
  void close_all(bool reset) noexcept;

private:
  [[nodiscard]] bool ask() noexcept override;
  void stop_asking() noexcept override { on->due(*this); }
  void nobody_waits() noexcept override { leave_line(); }

  [[nodiscard]] io::received_pieces& here() noexcept { return io::receiving::pieces; }
  void hear_ends() noexcept;
  [[nodiscard]] bool post() noexcept;
  void land(vtr::lease came) noexcept;
  void stand() noexcept;
  void leave_line() noexcept;
  bool go_on() noexcept;
};

// What the stream's other half learned of the connection.
void receive_state::hear_ends() noexcept {
  ended = ended_by_peer;
  failure = read_failure;
  if (!open && failure == io::error{})
    failure = io::error::connection_aborted;
}

// Gives Windows memory to receive into. False when there is none, or the connection is gone
// (read_failure says so then).
bool receive_state::post() noexcept {
  const std::size_t waiting = here().size();
  vtr::lease into;
  if (flowing) {
    // A short rest fits in front of what comes, and lies together with it then.
    vtr::buffer_pool& buffers = on->buffers();
    into = buffers.try_acquire(
        head + (waiting <= buffers.buffer_size() / 4 ? static_cast<std::uint32_t>(waiting) : 0));
  }
  if (into.empty())
    into = slots.try_acquire(head);
  if (into.empty())
    return false;
  const auto spare =
      into.spare().first(std::min<std::size_t>(into.spare().size(), most_unread - waiting));
  const registered_memory* memory = slots.region_of(spare);
  if (memory == nullptr)
    memory = on->regions().region_of(spare);
  if (!receive_into(part(*memory, spare.data(), spare.size()))) {
    read_failure = last_error();
    return false;
  }
  stream_state::receiving = std::move(into);
  return true;
}

bool receive_state::ask() noexcept {
  if (receive_posted)
    return true;
  hear_ends();
  if (ended || failure != io::error{})
    return false;
  if (here().first().size() != here().size())
    join(io::received_pieces::least_room); // what comes next goes behind it
  const bool others = stands ? on->line_tried_ : on->line_ != 0;
  if (!others && post()) {
    leave_line();
    return true;
  }
  hear_ends();
  if (failure != io::error{})
    return false;
  if (!others)
    on->line_tried_ = true;
  stand();
  return true;
}

// The next pass tries again, before the port can sleep.
void receive_state::stand() noexcept {
  if (!std::exchange(stands, true)) {
    ++on->line_;
    // Who holds a part gives its registered memory back: else two could wait for each other.
    if (here().size() != 0 && here().room_behind().empty())
      join(io::received_pieces::least_room);
  }
  on->due(*this);
}

void receive_state::leave_line() noexcept {
  if (std::exchange(stands, false))
    --on->line_;
}

// Received bytes come behind what lies here. Without a wait nothing that lies here moves.
void receive_state::land(vtr::lease came) noexcept {
  const auto bytes = came.bytes();
  std::span<std::byte> behind;
  if (waited_for())
    behind = here().room_behind(bytes.size());
  if (behind.empty())
    behind = here().room_in_last(bytes.size());
  if (behind.empty()) {
    here().append(std::move(came));
    return;
  }
  std::memcpy(behind.data(), bytes.data(), bytes.size());
  here().landed(here().hold_last(), bytes.size());
}

// The wait goes on, or ends. True when it resumed the reader.
bool receive_state::go_on() noexcept {
  hear_ends();
  if (wants_more() && ask())
    return false;
  leave_line();
  return resume_if_over();
}

void receive_state::completed(std::uint64_t id, std::int32_t status, std::uint32_t bytes) noexcept {
  if (id != receive_id) {
    stream_state::completed(id, status, bytes);
    return;
  }
  receive_posted = false;
  {
    vtr::lease came = std::move(stream_state::receiving); // goes back here when nothing is in it
    if (status == 0 && bytes == 0) {
      ended_by_peer = true;
    } else if (status != 0) {
      if (read_failure == io::error{})
        read_failure = iocp::from_win32(static_cast<std::uint32_t>(status));
    } else if (!stream_state::closed) {
      flowing = bytes >= came.tailroom() || bytes >= slots.buffer_size() - head;
      paused = bytes < came.tailroom();
      came.commit(bytes);
      land(std::move(came));
    }
  }
  close_when_answered();
  go_on();
}

bool receive_state::run() noexcept {
  const bool read = go_on();
  const bool wrote = stream_state::run();
  return read || wrote;
}

void receive_state::close_all(bool reset) noexcept {
  if (stream_state::closed)
    return;
  leave_line();
  in_slot = here().size() != 0 ? 1 : 0; // stream_state::close asks whether some were unread
  here().clear();
  io::receiving::closed = true;
  if (waited_for())
    on->due(*this);
  stream_state::close(reset);
}

io::outcome<receive_state*> open_receive(engine& on, iocp::native_socket socket,
                                         const receive_options& options) {
  const std::uint32_t buffer = on.options().buffer_size;
  if (options.slot_bytes == 0 || options.slot_bytes >= buffer ||
      slot_size(options.slot_bytes) >= buffer || options.most_unread == 0 ||
      options.most_unread > io::received_pieces::largest)
    io::raise_failure(io::error::invalid_argument);
  registered_pool& slots = on.slots(slot_size(options.slot_bytes));
  if (on.has_line() || slots.try_acquire(head).empty()) // it could not hear anything
    return std::unexpected(io::error::no_buffer_space);
  return open_state<receive_state>(on, socket, {.sends = options.sends, .slot_bytes = 0}, slots,
                                   options.most_unread);
}

stream_state& as_stream(receive_state& state) noexcept { return state; }
io::receiving* receiving_of(receive_state* state) noexcept { return state; }

void close_receive(receive_state* state, bool reset) noexcept {
  if (state != nullptr)
    in_event(*state, [&] { state->close_all(reset); });
}

void release_receive(receive_state* state) noexcept {
  if (state == nullptr)
    return;
  state->on->handle_gone();
  state->handle_gone = true;
  close_receive(state, false);
}

} // namespace vtr::rio::detail
