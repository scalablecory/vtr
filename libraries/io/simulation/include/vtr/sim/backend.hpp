// The op table every simulated device of one world shares (io_backend), the encoding of a
// result in its slots, and `raising_ops`, which turns a device's slot_awaiter policy into
// the form whose failures throw (decision 0096; slot_awaiter.hpp's `outcome`). Hosted only,
// like world.hpp.
#pragma once

#include <concepts>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>
#include <vtr/allocators/pages.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/growing_op_table.hpp>
#include <vtr/sim/world.hpp>

namespace vtr::sim {

// What a simulated operation keeps in its slot.
struct op_payload {
  void* object = nullptr;   // the device endpoint a pending receive waits on (cancel finds it)
  io::ipv4_endpoint peer{}; // a received datagram's source
  vtr::time::instant since; // when a pending receive began to wait
};

namespace detail {
// A device's state that operations can wait on; io_backend::make keeps a list of them.
struct endpoint {
  // Appends a line for each operation that waits on it (append_wait).
  virtual void list_waits(std::string& out) const = 0;

protected:
  endpoint() = default;
  ~endpoint() = default;
};

// One object io_backend::make() created, deleted with its own type when this is destroyed.
// Moves (the vector of them grows), never copies. Not std::unique_ptr: <memory> costs every
// includer about 2 s of compile (it pulls <ostream> and <format>).
class owned_object {
public:
  template <class T>
  explicit owned_object(T* object) noexcept
      : object_(object), destroy_([](void* p) { delete static_cast<T*>(p); }) {}
  owned_object(owned_object&& other) noexcept
      : object_(std::exchange(other.object_, nullptr)), destroy_(other.destroy_) {}
  owned_object(const owned_object&) = delete;
  owned_object& operator=(const owned_object&) = delete;
  owned_object& operator=(owned_object&&) = delete;
  ~owned_object() {
    if (object_ != nullptr)
      destroy_(object_);
  }

private:
  void* object_;           // the object, or null once moved from
  void (*destroy_)(void*); // deletes object_ as its own type
};
} // namespace detail

// The op table shared by every simulated device of one world (it grows from the system
// pages as operations need slots, as uring's does: decision 0124), and the owner of their
// state. Single-threaded, as the world.
class io_backend final : wait_lister {
public:
  using table_type = io::growing_op_table<op_payload>;
  // `owner` must outlive the backend.
  explicit io_backend(world& owner) noexcept : w_(&owner), table_(pages()) { owner.add(*this); }
  io_backend(const io_backend&) = delete;
  io_backend& operator=(const io_backend&) = delete;
  ~io_backend() { w_->remove(*this); }
  world& w() noexcept { return *w_; }
  table_type& table() noexcept { return table_; }

  // Delivers a terminal completion as an event at the current time.
  void complete_later(io::op_id id, std::int64_t result, std::uint32_t flags = 0);
  // Delivers a terminal completion now (inside an event); resumes the waiter.
  void complete_now(io::op_id id, std::int64_t result, std::uint32_t flags = 0);

  // Objects whose lifetime must cover scheduled events are kept here.
  template <class T, class... A>
  T* make(A&&... args) {
    T* raw = new T(std::forward<A>(args)...);
    owned_.emplace_back(raw);
    if constexpr (std::derived_from<T, detail::endpoint>)
      endpoints_.push_back(raw);
    return raw;
  }

  // A trace tag for a new device endpoint: per backend, so a world's trace depends only on
  // its own history (and its seed), never on what else ran in the process.
  std::uint64_t next_tag() noexcept { return ++tags_; }

  // The bytes of buffers that the streams hold for what arrived, and the leases of
  // stream::take(). `received_counter` is the streams'.
  [[nodiscard]] std::size_t received_held() const noexcept { return received_; }
  std::size_t& received_counter() noexcept { return received_; }

private:
  void list_waits(std::string& out) const override {
    for (const detail::endpoint* e : endpoints_)
      e->list_waits(out);
  }
  static void* take(void*, std::size_t bytes) noexcept { return alloc::pages::allocate(bytes); }
  static void give(void*, void* memory, std::size_t bytes) noexcept {
    alloc::pages::deallocate(memory, bytes);
  }
  static io::op_page_source pages() noexcept { return {nullptr, &take, &give}; }

  world* w_;
  table_type table_;
  std::size_t received_ = 0;                       // received_held(); counted by owned_'s streams
  std::vector<detail::owned_object> owned_;        // what make() created, freed with the backend
  std::vector<const detail::endpoint*> endpoints_; // those of owned_ that are endpoints
  std::uint64_t tags_ = 0;                         // the last tag next_tag() handed out
};

// Raw result encoding in slots: >= 0 success value, < 0 is -(io::error).
inline std::int64_t encode(io::error code) noexcept { return -static_cast<std::int64_t>(code); }
inline io::error decode(std::int64_t raw) noexcept { return static_cast<io::error>(-raw); }

// No codes besides is_outcome's stay values (a stream's and a packet port's operations).
constexpr bool no_more_values(io::error) noexcept { return false; }

// The slot_awaiter policy `Base` (whose completions carry every code) in the form whose
// failures throw: `Values` names the codes it keeps besides io::is_outcome's.
template <class Base, bool (*Values)(io::error) noexcept = &no_more_values>
struct raising_ops : Base {
  static constexpr bool outcome(io::error code) noexcept { return Values(code); }
};

} // namespace vtr::sim
