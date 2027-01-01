// The places of the connections over QUIC (vtr/web/detail/quic_places.hpp).
#include <vtr/web/detail/quic_places.hpp>

#include <algorithm>
#include <memory>
#include <new>
#include <utility>
#include <vtr/allocators/pages.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/crypto/bytes.hpp>
#include <vtr/web/serve_options.hpp>

namespace vtr::web::detail {

namespace {
constexpr std::size_t first_table = 256;
constexpr std::size_t each_in_table = 2 * sizeof(void*) + sizeof(std::uint32_t);
} // namespace

quic_places::quic_places(const session::config& tls, quic::connection_pools& pools,
                         const serving& all, unsigned most, server_of_all* of_all,
                         const behind* larger)
    : tls_(&tls), pools_(&pools), all_(&all), most_(most), of_all_(of_all), larger_(larger),
      rooms_(sizeof(place) + (larger == nullptr ? 0 : larger->size)), sessions_(sizeof(session)) {
  static_assert(alignof(place) <= buffer_pool::alignment);
  static_assert(alignof(session) <= buffer_pool::alignment);
  if (!add_place()) {
    give(table_);
    raise<out_of_space>(errc::no_buffer_space);
  }
}

quic_places::~quic_places() {
  for (std::size_t i = 0; i < used_; ++i)
    if (table_.places[i] != nullptr) {
      leaves(*table_.places[i]);
      end(*table_.places[i]);
    }
  give(table_);
}

void quic_places::give(const table& old) noexcept {
  if (old.room != 0)
    alloc::pages::deallocate(old.connections, old.room * each_in_table, alignof(void*));
}

bool quic_places::enlarge_table() noexcept {
  table next;
  next.room = std::max(first_table, table_.room * 2);
  void* const memory = alloc::pages::allocate(next.room * each_in_table, alignof(void*));
  if (memory == nullptr)
    return false;
  next.connections = static_cast<quic::connection**>(memory);
  next.places = reinterpret_cast<place**>(next.connections + next.room);
  next.holes = reinterpret_cast<std::uint32_t*>(next.places + next.room);
  std::uninitialized_copy_n(table_.connections, used_, next.connections);
  std::uninitialized_copy_n(table_.places, used_, next.places);
  std::uninitialized_copy_n(table_.holes, holes_, next.holes);
  if (ep_ != nullptr)
    ep_->use_slots({next.connections, used_});
  give(std::exchange(table_, next));
  return true;
}

bool quic_places::add_place() noexcept {
  if (holes_ == 0 && used_ == table_.room && !enlarge_table())
    return false;
  lease room = rooms_.try_acquire();
  if (room.empty())
    return false;
  std::byte* const at = room.storage();
  place* const it = ::new (static_cast<void*>(at)) place(
      *pools_, std::move(room), larger_ == nullptr ? nullptr : larger_->make(at + sizeof(place)));
  const std::size_t number = holes_ != 0 ? table_.holes[--holes_] : used_++;
  table_.connections[number] = &it->conn;
  table_.places[number] = it;
  if (ep_ != nullptr) {
    ep_->use_slots(slots());
    ep_->add_slot(number);
  }
  return true;
}

void quic_places::end(place& one) noexcept {
  const lease room = std::move(one.room); // goes back at the end of this function
  one.~place();
}

bool quic_places::adjust() noexcept {
  if (ep_->free_slots() <= few)
    for (std::size_t i = 0; i < at_a_time && add_place(); ++i) {
    }
  // More than come with one client, so that they go although others come.
  for (int i = 0; i < 4 && ep_->free_slots() > kept_free + ep_->in_use() / 4; ++i) {
    const std::size_t number = quic::endpoint::slot_of(*ep_->take_slot());
    end(*std::exchange(table_.places[number], nullptr));
    table_.connections[number] = nullptr;
    table_.holes[holes_++] = static_cast<std::uint32_t>(number);
  }
  return ep_->free_slots() > 1;
}

std::size_t quic_places::open() const noexcept {
  return ep_ == nullptr ? 0 : ep_->in_use() - std::min<std::size_t>(ep_->closing(), most_);
}

std::uint64_t quic_places::with_others() const noexcept {
  if (of_all_ == nullptr)
    return std::uint64_t{all_->connections} + open();
  // Those that `may_go_on` has given a place to are of_all_'s; here are the others of open().
  const std::size_t closing = ep_->closing();
  return std::uint64_t{of_all_->connections()} + unproven() + closing -
         std::min<std::size_t>(closing, most_);
}

namespace {
bool goes_on(const quic::connection& its) noexcept {
  using enum quic::conn_state;
  return its.state() == handshaking || its.state() == established;
}
} // namespace

bool quic_places::may_go_on(const quic::connection& its) noexcept {
  if (of_all_ == nullptr || most_ == no_limit || !goes_on(its) || !its.address_validated())
    return true;
  place& one = *table_.places[quic::endpoint::slot_of(its)];
  if (one.counts)
    return true;
  one.counts = of_all_->takes_connection(most_);
  if (!one.counts) {
    was_full_ = true;
    quic::endpoint::refuse(one.conn);
  }
  return one.counts;
}
void quic_places::turned(const quic::connection& its) noexcept {
  if (of_all_ != nullptr && !goes_on(its))
    leaves(*table_.places[quic::endpoint::slot_of(its)]);
}
void quic_places::leaves(place& one) noexcept {
  if (std::exchange(one.counts, false))
    of_all_->gives_connections(1);
}

std::size_t quic_places::short_at() const noexcept {
  // Refused neither here nor for the limit: the endpoint had no memory of its own.
  return short_ != 0 || was_full_ ? short_ : peak_;
}

quic::tls_session* quic_places::make(void* self, std::size_t index) noexcept {
  auto& it = *static_cast<quic_places*>(self);
  quic::endpoint& ep = *it.ep_;
  // The new one is not yet among them.
  ep.require_retry(ep.unproven() + 1 >= most_unproven);
  if (it.too_many() != 0) {
    it.was_full_ = true;
    return nullptr;
  }
  it.leaves(*it.table_.places[index]); // of the one before, if its end had no turn
  lease& room = it.table_.places[index]->tls;
  if (it.adjust())
    room = it.sessions_.try_acquire();
  if (room.empty()) {
    it.short_ = std::max(it.short_, ep.in_use());
    return nullptr;
  }
  it.peak_ = std::max(it.peak_, ep.in_use() + 1);
  return ::new (static_cast<void*>(room.storage())) session(*it.tls_);
}

std::size_t quic_places::too_many() const noexcept {
  const std::uint64_t there = with_others();
  return most_ == no_limit || there < most_ ? 0 : static_cast<std::size_t>(there - most_ + 1);
}

std::optional<quic::gave_way> quic_places::make_room(void* self, quic::endpoint& ep,
                                                     time::instant now,
                                                     std::span<std::byte> farewell) noexcept {
  return ep.make_room(static_cast<const quic_places*>(self)->too_many(), now, farewell);
}

void quic_places::done(void* self, std::size_t index) noexcept {
  lease& room = static_cast<quic_places*>(self)->table_.places[index]->tls;
  std::launder(reinterpret_cast<session*>(room.storage()))->~session();
  crypto::wipe({room.storage(), sizeof(session)});
  room.reset();
}

} // namespace vtr::web::detail
