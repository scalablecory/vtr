// Why there is no address, judged from what a client counts. A client counts what it meets,
// but not in which order, so its counters alone cannot tell an old refusal from the present
// silence. Here they are compared each time a question goes out: what was counted since the
// question before is what became of that one (decision 0244 item 4).
//
// The client is not changed for it. It gets a socket that passes everything on to the real
// one and tells of each question (asking_socket), and a source of pages that tells when there
// are none (telling_pages): without a buffer no question goes out.
#pragma once

#include <cstddef>
#include <optional>
#include <utility>
#include <vtr/allocators/allocator.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net_config/address_state.hpp>

namespace vtr::net::detail {

// `Stats` is the client's counters and `State` its states. `Judge(before, after, asked_in)`
// says what stood in the way, or nothing while things go forward.
template <class Stats, class State,
          std::optional<address_trouble> (*Judge)(const Stats& before, const Stats& after,
                                                  State asked_in) noexcept>
class question_log {
public:
  [[nodiscard]] address_trouble trouble() const noexcept { return trouble_; }

  // Nothing is known: at the start of a run, and after a move to another network. What was
  // counted until now is no matter any more.
  void start(const Stats& counted) noexcept {
    before_ = counted;
    trouble_ = address_trouble::pending;
    answer_due_ = false;
  }
  // There is an address, so what stood in the way no longer does.
  void given() noexcept { trouble_ = address_trouble::pending; }
  void no_buffer() noexcept { trouble_ = address_trouble::no_buffer; }

  // A message goes out while the client is in `now`. `answer_due`: whether its silence would
  // mean anything; it does not after a DECLINE, or when an address is given back.
  void question(const Stats& counted, State now, bool answer_due) noexcept {
    take(Judge(before_, counted, asked_in_), answer_due_);
    before_ = counted;
    asked_in_ = now;
    answer_due_ = answer_due;
  }
  // The address has gone. The next question judges the same once more.
  void gone(const Stats& counted) noexcept { take(Judge(before_, counted, asked_in_), false); }

private:
  void take(std::optional<address_trouble> found, bool answer_was_due) noexcept {
    if (!found || (!answer_was_due &&
                   (*found == address_trouble::silence || *found == address_trouble::unconfirmed)))
      return;
    trouble_ = *found;
  }

  Stats before_{};   // as of the last question
  State asked_in_{}; // the client's state at the last question
  address_trouble trouble_ = address_trouble::pending;
  bool answer_due_ = false; // of the last question
};

// `Socket` as a client uses it, which calls `asker.question()` before each message.
template <class Socket, class Asker>
class asking_socket {
public:
  using endpoint_type = typename Socket::endpoint_type;
  // `asker` must outlive this.
  asking_socket(Socket&& socket, Asker& asker) noexcept
      : socket_(std::move(socket)), asker_(&asker) {}

  auto receive_from(vtr::lease buffer, io::cancel_token stop = {}) {
    return socket_.receive_from(std::move(buffer), stop);
  }
  // The return types are written out: a deduced one would need these bodies, and with them
  // the whole of `Asker`, where the client's type is only named.
  auto send_to(vtr::lease buffer, endpoint_type to, io::cancel_token stop = {})
      -> decltype(std::declval<Socket&>().send_to(std::move(buffer), to, stop)) {
    asker_->question();
    return socket_.send_to(std::move(buffer), to, stop);
  }
  template <class Address>
  auto send_from(vtr::lease buffer, Address source, endpoint_type to, io::cancel_token stop = {})
      -> decltype(std::declval<Socket&>().send_from(std::move(buffer), source, to, stop)) {
    asker_->question();
    return socket_.send_from(std::move(buffer), source, to, stop);
  }
  [[nodiscard]] endpoint_type local_endpoint() const noexcept { return socket_.local_endpoint(); }

private:
  Socket socket_;
  Asker* asker_;
};

// `Pages`, which calls `asker.out_of_pages()` when it has none to give. The pool that takes
// from it needs a small record too, from the default pool: when only that one is refused,
// the next question that goes out tells instead.
template <alloc::allocator Pages, class Asker>
class telling_pages {
public:
  constexpr telling_pages(Pages pages, Asker& asker) noexcept : pages_(pages), asker_(&asker) {}
  void* allocate(std::size_t bytes, std::size_t align) noexcept {
    void* const run = pages_.allocate(bytes, align);
    if (run == nullptr)
      asker_->out_of_pages();
    return run;
  }
  void deallocate(void* run, std::size_t bytes, std::size_t align) noexcept {
    pages_.deallocate(run, bytes, align);
  }

private:
  [[no_unique_address]] Pages pages_;
  Asker* asker_;
};

} // namespace vtr::net::detail
