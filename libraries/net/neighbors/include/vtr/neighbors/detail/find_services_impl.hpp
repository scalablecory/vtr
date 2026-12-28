// The bodies of vtr/neighbors/find_services.hpp.
#pragma once

#include <new>
#include <optional>
#include <string_view>
#include <utility>
#include <vtr/allocators/pool.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/neighbors/find_services.hpp>

namespace vtr::net {

inline service_list::~service_list() {
  while (first_ != nullptr) {
    node* const next = first_->next;
    first_->~node();
    alloc::default_pool{}.deallocate(first_, sizeof(node), alignof(node));
    first_ = next;
  }
}

inline void service_list::add(const service& one) {
  void* const block = alloc::default_pool{}.allocate(sizeof(node), alignof(node));
  if (block == nullptr)
    vtr::raise<vtr::out_of_space>(look_error::no_memory);
  first_ = ::new (block) node{first_, one};
  ++size_;
}

// Sorted runs of 1, 2, 4 ... are merged two by two.
inline void service_list::sort() noexcept {
  const auto cut = [](node* from, std::size_t after) { // gives what follows
    for (; from != nullptr && after > 1; --after)
      from = from->next;
    return from == nullptr ? nullptr : std::exchange(from->next, nullptr);
  };
  for (std::size_t run = 1; run < size_; run *= 2) {
    node* rest = std::exchange(first_, nullptr);
    node** end = &first_;
    while (rest != nullptr) {
      node *a = rest, *b = cut(a, run);
      rest = cut(b, run);
      while (a != nullptr || b != nullptr) {
        const bool from_b = a == nullptr || (b != nullptr && std::string_view(b->here.name) <
                                                                 std::string_view(a->here.name));
        node*& taken = from_b ? b : a;
        *end = taken;
        end = &taken->next;
        taken = taken->next;
      }
    }
  }
}

namespace detail {

// Throws what stood in the way of a search that heard nobody.
[[noreturn]] inline void raise_look_trouble(mdns::trouble why) {
  switch (why) {
  case mdns::trouble::port_taken:
    vtr::raise<vtr::state_conflict>(look_error::port_taken);
  case mdns::trouble::not_allowed:
    vtr::raise<vtr::io_failure>(look_error::not_allowed);
  case mdns::trouble::no_buffer:
    vtr::raise<vtr::out_of_space>(look_error::no_memory);
  case mdns::trouble::not_sent:
    vtr::raise<vtr::io_failure>(look_error::not_heard);
  default:
    vtr::raise<vtr::connection_failure>(look_error::no_network);
  }
}

// A computer that asks for its own address when the program starts gets it so late at the most.
inline constexpr time::duration first_address_within = time::seconds(30);

// Whether the network may still get its first address: false where that is somebody else's work,
// and done before the program begins.
template <class Source>
bool address_may_come(Source& net) {
  if constexpr (requires { service_source<Source>::address_may_come(net); })
    return service_source<Source>::address_may_come(net);
  else
    return false;
}

// Looks for so long, from when it hears on a link, puts what is there in `out`, and ends the scope.
template <class Source>
task<void> look_and_stop(Source& net, time::duration within, service_browser& found,
                         service_list& out, mdns::trouble& why, exec::open_scope& scope) {
  exec::executor& loop = service_source<Source>::loop(net);
  const io::cancel_token stop = scope.token();
  scope.start(found.run(stop));
  const time::instant began = loop.now();
  while (found.trouble() != mdns::trouble::none && !stop.requested()) {
    const time::duration passed = loop.now() - began;
    if (passed >= within && (found.trouble() != mdns::trouble::no_address ||
                             passed >= first_address_within || !address_may_come(net)))
      break;
    (void)co_await loop.sleep_for(time::milliseconds(50), stop);
  }
  if (found.trouble() == mdns::trouble::none)
    (void)co_await loop.sleep_for(within, stop);
  if (stop.requested())
    co_return;
  while (!found.book().work(loop.now(), one_piece)) // a long list leaves others their turn
    co_await loop.yield();
  found.each([&](const service& one) { out.add(one); });
  out.sort();
  out.set_left_some_out(found.left_out() != 0);
  why = found.trouble();
  scope.cancel();
}

template <class Source>
task<std::optional<service_list>> look_once(Source& net, service_kind kind, look_options how,
                                            io::cancel_token stop) {
  if (how.within <= time::duration::zero() || how.most == 0)
    vtr::raise<vtr::invalid_argument>(look_error::bad_options);
  service_browser found(net, kind, {.most = how.most, .links = how.links});
  service_list out;
  mdns::trouble why = mdns::trouble::none;
  co_await exec::with_scope(stop, [&](exec::open_scope& scope) {
    return look_and_stop(net, how.within, found, out, why, scope);
  });
  if (stop.requested())
    co_return std::nullopt;
  if (why != mdns::trouble::none && out.empty())
    raise_look_trouble(why);
  co_return std::move(out);
}

} // namespace detail

template <browsable Source>
task<service_list> find_services(Source& net, service_kind kind, look_options how) {
  auto found = co_await detail::look_once(net, kind, how, {});
  co_return std::move(*found); // there was no token
}
template <browsable Source>
task<std::optional<service_list>> find_services(Source& net, service_kind kind, look_options how,
                                                io::cancel_token stop) {
  return detail::look_once(net, kind, how, stop);
}

} // namespace vtr::net
