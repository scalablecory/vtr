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
  node** at = &first_;
  while (*at != nullptr && std::string_view((*at)->here.name) <= one.name)
    at = &(*at)->next;
  *at = ::new (block) node{*at, one};
  ++size_;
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

// Looks for so long, puts what is there in `out`, and ends the scope.
inline task<void> look_and_stop(exec::executor& loop, time::duration within, service_browser& found,
                                service_list& out, mdns::trouble& why, exec::open_scope& scope) {
  scope.start(found.run(scope.token()));
  (void)co_await loop.sleep_for(within, scope.token());
  if (scope.token().requested())
    co_return;
  found.each([&](const service& one) { out.add(one); });
  why = found.trouble();
  scope.cancel();
}

template <class Source>
task<std::optional<service_list>> look_once(Source& net, service_kind kind, look_options how,
                                            io::cancel_token stop) {
  if (how.within <= time::duration::zero() || how.most == 0)
    vtr::raise<vtr::invalid_argument>(look_error::bad_options);
  service_browser found(net, kind, {.most = how.most, .links = how.links});
  exec::executor& loop = service_source<Source>::loop(net);
  service_list out;
  mdns::trouble why = mdns::trouble::none;
  co_await exec::with_scope(stop, [&](exec::open_scope& scope) {
    return look_and_stop(loop, how.within, found, out, why, scope);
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
