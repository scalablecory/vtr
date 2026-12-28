// Which printers are there, asked once (decision 0261):
//
//   const auto printers = co_await net::find_services(net, net::kind::printers);
//   for (const net::service& printer : printers)
//     std::println("{} at {}", printer.name, io::text(printer.address).c_str());
//
// It looks for three and a half seconds, and then has all who answered. That is for a list that
// somebody looks at, or for a program that asks for its printer when it needs it. It misses who
// answers later: a printer that sleeps, or one on a radio that lost three questions. `.within`
// makes it look longer. A program that stays, and wants to know when one comes or goes, follows
// them with a net::service_browser (vtr/neighbors/service_browser.hpp).
//
// An empty list means that this computer asked and heard of nobody: a firewall that drops the
// answers looks the same. When it could not ask at all, or on no link could hear, it throws and
// says why, after the time that it had to look.
#pragma once

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/mdns/trouble.hpp>
#include <vtr/neighbors/look_error.hpp>
#include <vtr/neighbors/service.hpp>
#include <vtr/neighbors/service_browser.hpp>
#include <vtr/net/neighborhood.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net {

// How find_services goes about it.
struct look_options {
  // For so long, and never shorter, from when this computer is in a network. One without an
  // operating system waits for its first address before, as net.connect does. The questions leave
  // after 0.1, 1.1, 3.1 and 7.1 s at the latest, and no sooner (RFC 6762 5.2): the time is to
  // have the answer to the last one.
  time::duration within = time::milliseconds(3500);
  std::uint32_t most = mdns::no_limit; // services in the list
  link_choice links{};                 // as browser_options::links
};

// The services that find_services found, by their names in the order of their letters' bytes. It
// owns them.
class service_list {
  struct node {
    node* next;
    service here;
  };

public:
  // Good as long as the list is not added to.
  class iterator {
  public:
    using value_type = service;
    using difference_type = std::ptrdiff_t;
    iterator() noexcept = default;
    const service& operator*() const noexcept { return at_->here; }
    const service* operator->() const noexcept { return &at_->here; }
    iterator& operator++() noexcept {
      at_ = at_->next;
      return *this;
    }
    iterator operator++(int) noexcept {
      iterator old = *this;
      ++*this;
      return old;
    }
    bool operator==(const iterator&) const noexcept = default;

  private:
    friend class service_list;
    explicit iterator(const node* at) noexcept : at_(at) {}
    const node* at_ = nullptr;
  };

  service_list() noexcept = default;
  service_list(service_list&& other) noexcept
      : first_(std::exchange(other.first_, nullptr)), size_(std::exchange(other.size_, 0)),
        left_some_out_(std::exchange(other.left_some_out_, false)) {}
  service_list& operator=(service_list other) noexcept {
    std::swap(first_, other.first_);
    std::swap(size_, other.size_);
    std::swap(left_some_out_, other.left_some_out_);
    return *this;
  }
  ~service_list();

  [[nodiscard]] iterator begin() const noexcept { return iterator(first_); }
  [[nodiscard]] iterator end() const noexcept { return iterator(); }
  [[nodiscard]] bool empty() const noexcept { return first_ == nullptr; }
  [[nodiscard]] std::size_t size() const noexcept { return size_; }
  // The first one; there is one.
  [[nodiscard]] const service& front() const noexcept { return first_->here; }
  // Whether somebody answered for whom there was no place during the search: the list had
  // look_options::most, or there was no memory.
  [[nodiscard]] bool left_some_out() const noexcept { return left_some_out_; }

  // Puts it in front of the others. Throws: `out_of_space` when there is no memory for it.
  void add(const service& one);
  // By their names; those of one name stay in the order in which they are.
  void sort() noexcept;
  // What left_some_out says from now on.
  void set_left_some_out(bool now) noexcept { left_some_out_ = now; }

private:
  node* first_ = nullptr;
  std::size_t size_ = 0;
  bool left_some_out_ = false;
};

// Looks for services of `kind`, "_http._tcp" or net::kind::printers, on a network or on the links
// of a machine_name. With a token it gives a std::optional, empty when it was stopped.
// Throws: look_error: `connection_failure` (no_network), `state_conflict` (port_taken),
// `io_failure` (not_allowed, not_heard), `out_of_space` (no_memory), and `invalid_argument`
// (bad_options); `invalid_argument` with mdns::text_error::service_type for a type that is none.
template <browsable Source>
task<service_list> find_services(Source& net, service_kind kind, look_options how = {});
template <browsable Source>
task<std::optional<service_list>> find_services(Source& net, service_kind kind, look_options how,
                                                io::cancel_token stop);

} // namespace vtr::net

#include <vtr/neighbors/detail/find_services_impl.hpp> // IWYU pragma: keep
