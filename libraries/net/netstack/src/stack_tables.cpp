// The stack's tables (decision 0113 item 15): the limits a protocol_stack is built with,
// checked against its protocols; the one run that holds every table, laid out and built
// in place by the constructor; and the tables destroyed before the protocol_stack gives
// the run back. A table of a protocol not linked has no entries, and IPv6's layout is
// reached only from an IPv6 stack's templates (stack::table_bytes, build_tables). The
// connection slots are not in the run: it holds their chunk directory (slot_chunks.hpp).
#include <vtr/net/detail/stack_internal.hpp>

#include <limits>
#include <memory>
#include <new>

namespace vtr::net {

namespace {

// One entry, value-initialized. Out of line, so a table's loop holds a call, not the
// entry's initialization unrolled (the run is built once; its code is the image's).
template <class T>
[[gnu::noinline]] void build_entry(T* entry) noexcept {
  ::new (static_cast<void*>(entry)) T();
}

// Places tables one after another in a run, each at its type's alignment, and builds
// their entries. Without a run it only counts the bytes; a size past std::size_t
// saturates (a run no page source gives).
class carver {
public:
  carver(std::byte* run, std::size_t used) noexcept : run_(run), used_(used) {}
  template <class T>
  T* place(std::size_t count) noexcept {
    static_assert(alignof(T) <= stack::table_align);
    // T may be a pointer (the timer heap's entries): its own size is the one meant.
    T* first =
        static_cast<T*>(take(count, sizeof(T), alignof(T))); // NOLINT(bugprone-sizeof-expression)
    if (first != nullptr)
      for (std::size_t i = 0; i < count; ++i)
        build_entry(first + i);
    return first;
  }
  template <class T>
  std::span<T> table(std::size_t count) noexcept {
    T* first = place<T>(count);
    return first == nullptr ? std::span<T>{} : std::span<T>(first, count);
  }
  [[nodiscard]] std::size_t used() const noexcept { return used_; }

private:
  // `count` entries of `size` bytes at `align`: where they go in the run (null without
  // one), the bytes used advanced past them.
  [[gnu::noinline]] void* take(std::size_t count, std::size_t size, std::size_t align) noexcept {
    std::size_t start = 0, bytes = 0;
    if (__builtin_add_overflow(used_, align - 1, &start) ||
        __builtin_mul_overflow(count, size, &bytes) ||
        __builtin_add_overflow(start & ~(align - 1), bytes, &used_)) {
      used_ = std::numeric_limits<std::size_t>::max();
      return nullptr;
    }
    return run_ == nullptr ? nullptr : run_ + (start & ~(align - 1));
  }
  std::byte* run_;
  std::size_t used_;
};

template <class T>
void destroy(std::span<T> table) noexcept {
  std::destroy(table.begin(), table.end());
}

// A count past a 32-bit bound (a function, so a 32-bit std::size_t's comparison is not one
// its compiler calls always false).
constexpr bool over(std::size_t count, std::uint64_t bound) noexcept { return count > bound; }

[[noreturn]] void refuse_limits() {
  vtr::raise<vtr::invalid_argument>(io::error::invalid_argument);
}

} // namespace

stack_limits stack::effective_limits(const stack_limits& limits,
                                     stack_protocols protocols) noexcept {
  stack_limits counts = limits;
  if (!protocols.tcp)
    counts.connections = 0;
  // The other protocols' counts stay: only a stack linking one lays its tables out or
  // checks them.
  return counts;
}

void stack::check_limits(const stack_limits& limits, stack_protocols protocols) {
  const stack_limits n = effective_limits(limits, protocols);
  // Slot numbers are 32-bit: connections and listeners signed (the 4-tuple index, the timer
  // heap's positions and a connection's `listener`, -1 for none), UDP sockets unsigned (a
  // handle's index, 0xffffffff for none).
  if ((protocols.tcp && (n.connections == 0 || over(n.connections, detail::max_slots))) ||
      over(n.listeners, 0x7fffffff) || over(n.udp_sockets, 0xfffffffe) ||
      (protocols.reassembly && n.reassembly == 0))
    refuse_limits();
  // IPv6: an address at least (the link-local one) and at most 16, a neighbor entry, at
  // most 64 application groups, 1 to 255 routers (the round robin's index is 8-bit), a
  // prefix and a destination entry, and reassembly (RFC 8200 5: a node MUST reassemble).
  if (protocols.ipv6 &&
      (n.ipv6_addresses == 0 || n.ipv6_addresses > 16 || n.ipv6_neighbors == 0 ||
       n.ipv6_groups > 64 || n.ipv6_routers == 0 || n.ipv6_routers > 255 || n.ipv6_prefixes == 0 ||
       n.ipv6_destinations == 0 || n.ipv6_reassembly == 0))
    refuse_limits();
}

std::size_t stack::lay_out_v6(std::byte* run, const stack_limits& n) noexcept {
  carver c(run, 0);
  // The view first, at the run's start (set_ipv6 finds it there), then the state and the
  // tables.
  v6::view* v = c.place<v6::view>(1);
  v6::state* s = c.place<v6::state>(1);
  auto addresses = c.table<v6::address_slot>(n.ipv6_addresses);
  auto neighbors = c.table<v6::neighbor>(n.ipv6_neighbors);
  auto routers = c.table<v6::router>(n.ipv6_routers);
  auto prefixes = c.table<v6::prefix>(n.ipv6_prefixes);
  auto pending = c.table<v6::pending_frame>(n.ipv6_neighbors < 4 ? 4 : n.ipv6_neighbors);
  auto groups = c.table<v6::group>(n.ipv6_addresses + n.ipv6_groups);
  auto destinations = c.table<v6::destination>(n.ipv6_destinations);
  auto udp_errors = c.table<v6::udp_error_addrs>(n.udp_sockets);
  auto reasm = c.table<v6::reasm_slot>(n.ipv6_reassembly);
  if (v != nullptr)
    *v = {addresses, neighbors,    routers,    prefixes, pending,
          groups,    destinations, udp_errors, reasm,    s};
  return c.used();
}

std::size_t stack::lay_out_tcp(std::byte* run, std::size_t used, const stack_limits& n,
                               tables* out) noexcept {
  using chunks = detail::slot_chunks<conn_slot>;
  // A full chunk and its IPv6 addresses fit the 64 KiB run the page heap rounds it to: a
  // byte over would double it (the slots hold their buffers as held_buffer, not lease).
  static_assert(detail::chunk_max * (sizeof(conn_slot) + sizeof(v6::conn_addrs)) <= 65536);
  carver c(run, used);
  // The sized-once parts (the slots come in chunks, from the page source): the chunk
  // directory, the free-slot bitmap, the generations, the 4-tuple index (twice the limit at
  // least, a power of two; past std::size_t it saturates) and the timer heap.
  auto directory = c.table<detail::slot_chunk<conn_slot>>(chunks::directory_size(n.connections));
  auto bits = c.table<std::uint64_t>(chunks::bitmap_words(n.connections));
  auto generations = c.table<std::uint16_t>(n.connections);
  const std::size_t buckets = n.connections > std::numeric_limits<std::size_t>::max() / 4
                                  ? std::numeric_limits<std::size_t>::max()
                                  : std::bit_ceil(2 * n.connections);
  auto conn_index = c.table<index_entry>(buckets);
  auto timer_heap = c.table<conn_slot*>(n.connections);
  auto due = c.table<std::uint32_t>(n.connections);
  auto* lists = c.place<detail::slot_lists<conn_slot>>(1);
  if (out != nullptr) {
    out->conns = chunks(directory, bits, generations, out->conn_extra, out->chunk_source);
    out->conn_index = conn_index;
    out->timer_heap = timer_heap;
    out->due = due;
    out->lists = lists;
  }
  return c.used();
}

std::size_t stack::lay_out_reasm(std::byte* run, std::size_t used, const stack_limits& n,
                                 tables* out) noexcept {
  carver c(run, used);
  auto reasm = c.table<reasm_slot>(n.reassembly);
  if (out != nullptr)
    out->reasm = reasm;
  return c.used();
}

std::size_t stack::lay_out_v4(std::byte* run, std::size_t used, const stack_limits& n,
                              tables* out) noexcept {
  carver c(run, used);
  tables counted{}; // the tables of a count only, not built
  tables& t = out != nullptr ? *out : counted;
  t.listeners = c.table<listener_slot>(n.listeners);
  t.udps = c.table<udp_slot>(n.udp_sockets);
  // One entry a socket and a listener at most (their sum saturates where it would wrap).
  const std::size_t bound = n.listeners > std::numeric_limits<std::size_t>::max() - n.udp_sockets
                                ? std::numeric_limits<std::size_t>::max()
                                : n.listeners + n.udp_sockets;
  t.ports = c.table<detail::port_entry>(detail::port_index::buckets_for(bound));
  t.pending = c.table<pending_frame>(n.arp_pending);
  t.path_mtus = c.table<path_mtu_entry>(n.path_mtus);
  t.groups = c.table<igmp::group>(n.groups);
  t.routes = c.table<ip::route>(n.routes);
  t.igmp = n.groups > 0 ? c.place<igmp::state>(1) : nullptr;
  return c.used();
}

void stack::destroy_tcp_tables() noexcept {
  conns_.give_back_all(); // its directory, bitmap and generations are trivially destroyed
  destroy(conn_index_);
  destroy(timer_heap_);
  destroy(due_);
}

void stack::destroy_reasm_table() noexcept { destroy(reasm_); }

void stack::destroy_tables() noexcept {
  destroy(listeners_);
  destroy(udps_);
  destroy(pending_);
  destroy(path_mtus_);
  destroy(groups_);
  destroy(routes_);
  if (igmp_ != nullptr)
    std::destroy_at(igmp_);
}

void stack::set_ipv6(std::byte* run, const ipv6_config& v6cfg) noexcept {
  VTR_ASSERT(v6cfg.reassembly.buffer_size() >= ipv6_min_reassembly_lease);
  v6_ = std::launder(reinterpret_cast<v6::view*>(run)); // built there by lay_out_v6
  v6_->s->iid_key = v6cfg.stable_secret;
  enable_reassembly(v6cfg.reassembly);
}

void stack::destroy_v6_tables() noexcept {
  const v6::view v = *v6_;
  destroy(v.addresses);
  destroy(v.neighbors);
  destroy(v.routers);
  destroy(v.prefixes);
  destroy(v.pending);
  destroy(v.groups);
  destroy(v.destinations);
  destroy(v.udp_errors);
  destroy(v.reasm);
  std::destroy_at(v.s);
  std::destroy_at(v6_);
  v6_ = nullptr;
}

stack_limits stack::limits() const noexcept {
  stack_limits built{.connections = conns_.limit(),
                     .listeners = listeners_.size(),
                     .udp_sockets = udps_.size(),
                     .arp_pending = pending_.size(),
                     .reassembly = reasm_.size(),
                     .path_mtus = path_mtus_.size(),
                     .groups = groups_.size(),
                     .routes = routes_.size(),
                     .ipv6_addresses = 0,
                     .ipv6_neighbors = 0,
                     .ipv6_groups = 0,
                     .ipv6_reassembly = 0,
                     .ipv6_routers = 0,
                     .ipv6_prefixes = 0,
                     .ipv6_destinations = 0};
  if (v6_ != nullptr) {
    built.ipv6_addresses = v6_->addresses.size();
    built.ipv6_neighbors = v6_->neighbors.size();
    built.ipv6_groups = v6_->groups.size() - v6_->addresses.size();
    built.ipv6_reassembly = v6_->reasm.size();
    built.ipv6_routers = v6_->routers.size();
    built.ipv6_prefixes = v6_->prefixes.size();
    built.ipv6_destinations = v6_->destinations.size();
  }
  return built;
}

} // namespace vtr::net
