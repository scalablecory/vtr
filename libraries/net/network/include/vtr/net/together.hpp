// An object that the programs of all cores have together at one port (vtr/net/on_core.hpp, decision
// 0289), for a server that is one server and not one for each core: its key, a limit, whether a
// line was told.
//
//   auto listener = net.listen(at);
//   net::together<my_server_state> all(listener);
//   ++all->requests; // several threads: its members are atomics, sync::guarded or const
//
// The first core that asks makes it, from the number of cores; the last that lets it go ends it, on
// its own thread. The listeners at that port may be closed before that. With one core it is
// that core's alone.
#pragma once

#include <cstddef>
#if !__STDC_HOSTED__
#include <new>
#include <vtr/allocators/pages.hpp>
#endif

namespace vtr::net {

namespace detail {

// What a port knows of the object of its cores. Written under the guard of the ports.
struct held_together {
  const void* type;         // the address of an object for each T
  std::size_t users = 1;    // `together`s
  void* its_port = nullptr; // null once that port has other cores, and with one core
};
template <class T>
struct held_as : held_together {
  static inline char tag = 0; // not const: a linker may make one of two that say the same
  explicit held_as(std::size_t cores) : held_together{.type = &tag}, it(cores) {}
#if !__STDC_HOSTED__ // an image has no operator new for everything, and few of these
  static void* operator new(std::size_t size) {
    if (void* const room = alloc::pages::allocate(size, alignof(held_as)))
      return room;
    throw std::bad_alloc(); // as the other one: `hold` turns it into out_of_space
  }
  static void operator delete(void* room, std::size_t size) noexcept {
    alloc::pages::deallocate(room, size, alignof(held_as));
  }
#endif
  T it;
};
// Lets one go: whether that was the last.
struct release_of_held {
  void* of; // the run's doors; null with one core
  bool (*last)(void* of, held_together& it) noexcept;
};

} // namespace detail

// See the top of this file. It ends before its network and does not move.
template <class T>
class together {
public:
  // At a listener of a core. Throws: invalid_argument when another core has another type there;
  // out_of_space (no_buffer_space); what T's constructor throws.
  template <class Listener>
  explicit together(Listener& at) : held_(at.template hold<T>(let_go_)) {}
  together(const together&) = delete;
  together& operator=(const together&) = delete;
  ~together() {
    if (let_go_.last(let_go_.of, *held_))
      delete held_;
  }

  [[nodiscard]] T& operator*() const noexcept { return held_->it; }
  [[nodiscard]] T* operator->() const noexcept { return &held_->it; }

private:
  detail::release_of_held let_go_; // written by the listener's hold
  detail::held_as<T>* held_;
};

} // namespace vtr::net
