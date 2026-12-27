// The adapter that comes back (kept_adapter.hpp): one coroutine that starts one after another, and
// the receive that waits across them.
#include <algorithm>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/hyperv/kept_adapter.hpp>

namespace vtr::hyperv {

namespace {

constexpr time::duration first_pause = time::seconds(1), longest_pause = time::seconds(60);

constexpr std::size_t pages_for(std::size_t bytes) noexcept {
  return (bytes + shared_page_bytes - 1) / shared_page_bytes;
}

} // namespace

kept_adapter::kept_adapter(guest& vm, adapter_options options) noexcept
    : device(vm), options_(options), nic_(vm.loop(), vm.bus(), vm.interrupts()),
      why_(describe(guest_error::no_adapter)) {
  VTR_ASSERT(options.valid());
  if (vm.running())
    panic("kept_adapter: run() has begun without it: make it before run()");
}

kept_adapter::~kept_adapter() {
  VTR_ASSERT(waiter_ == nullptr);
  check_free();
}

netvsc_slots kept_adapter::slots() const noexcept {
  return netvsc_slots::most(options_.ring_pages * shared_page_bytes,
                            options_.receive_pages * shared_page_bytes);
}

// What an adapter shares with the host.
std::size_t kept_adapter::shared_pages() const noexcept {
  return 2 * options_.ring_pages + options_.receive_pages + pages_for(slots().work_bytes());
}

std::size_t kept_adapter::withheld_pages() const noexcept {
  if (vm_->bus().withheld_pages() == 0)
    return 0;
  return pages_gone_ + (nic_.lost() ? shared_pages() : 0);
}

bool kept_adapter::waits_in_vain() const noexcept {
  return silent_ && !lost_ && (!nic_.idle() || vm_->bus().find_offer(network_class));
}

kept_adapter::standing kept_adapter::stands() const noexcept {
  if (lost_ || waits_in_vain())
    return standing::in_vain;
  return asking_ && !nic_.running() ? standing::under_way : standing::settled;
}

// Counts what an adapter that is no more had, and `back` does not have.
void kept_adapter::count_gone(const netvsc_memory& back) noexcept {
  pages_gone_ += shared_pages() -
                 (back.rings.capacity() + back.receive_buffer.capacity() + back.work.capacity()) /
                     shared_page_bytes;
}

const char* kept_adapter::why_gone() const noexcept {
  if (!nic_.running())
    return why_;
  return nic_.link_up() ? "it is there" : describe(guest_error::adapter_unplugged);
}

// One adapter, from its start to its end, which is thrown; or until `stop`.
task<void> kept_adapter::serve(channel_offer offer, io::cancel_token stop) {
  netvsc_memory memory{.rings = vm_->pages(2 * options_.ring_pages),
                       .receive_buffer = vm_->pages(options_.receive_pages),
                       .work = vm_->pages(pages_for(slots().work_bytes())),
                       .records = vm_->pages(pages_for(slots().record_bytes()))};
  const netvsc_config config{
      .vp = vm_->vp(), .out_ring_bytes = options_.ring_pages * shared_page_bytes, .slots = slots()};
  const bool started = co_await nic_.start(offer, std::move(memory), config, stop);
  if (!started)
    co_return;
  mac_ = nic_.mac();
  silent_ = false;
  ++adapters_;
  (void)co_await waits_.until(
      vm_->loop(), [this]() noexcept { return !nic_.running(); }, time::instant::max(), stop);
  nic_.check();
}

// Keeps what ended an adapter, or a try to start one.
void kept_adapter::ended(const vtr::failure& why) noexcept {
  // The host still owes the answer to the last try: that is the cause, not that the channel is
  // in use.
  if (silent_ && why.is(error::channel_in_use))
    return;
  silent_ = why.is(error::host_timeout);
  why_ = why.what();
  if (silent_) {
    why_ = describe(guest_error::adapter_silent);
    if (nic_.idle()) // it did not even open, and give_back() knows nothing of the rings
      pages_gone_ += 2 * options_.ring_pages;
  } else if (why.is(error::channel_ended) || why.is(error::offer_gone)) {
    why_ = describe(guest_error::adapter_gone);
  }
}

// A conversion boundary (decision 0096 item 17): a failure becomes why_, and the next try.
task<void> kept_adapter::keep_going(io::cancel_token stop) {
  exec::executor& loop = vm_->loop();
  time::duration pause = first_pause;
  unsigned next = 0; // which of the offers to try
  kept_ = true;
  silent_ = false; // a new time on the bus: the host owes nothing
  pages_gone_ = 0; // the machine left the bus since, or run() did not get here
  while (!stop.requested()) {
    const time::instant began = loop.now();
    try {
      auto offer = vm_->bus().find_offer(network_class, next);
      if (!offer)
        offer = co_await vm_->bus().wait_offer(network_class, 0, time::instant::max(), stop);
      asking_ = true;
      if (offer)
        co_await serve(*offer, stop);
    } catch (const vtr::failure& why) {
      ended(why);
    }
    // Asked to end, it leaves what remains to give_back().
    while (!stop.requested() && !nic_.idle() && !lost_) {
      try {
        const netvsc_memory back = co_await nic_.stop(stop);
        if (nic_.idle()) {
          count_gone(back);
          if (back.rings.empty())
            vm_->heard(false);
        }
      } catch (const io_failure&) {
        lost_ = true;
      } catch (const vtr::failure&) {
        // No memory for its frames, now.
      }
      if (!nic_.idle() && !lost_)
        (void)co_await loop.sleep_for(first_pause, stop);
    }
    asking_ = false;
    if (lost_) {
      vm_->heard(false);
      break;
    }
    if (loop.now() - began >= longest_pause)
      pause = first_pause;
    // The next offer at once, and after the last one a pause.
    if (vm_->bus().find_offer(network_class, ++next))
      continue;
    next = 0;
    (void)co_await loop.sleep_for(pause, stop);
    pause = {std::min(2 * pause.ns, longest_pause.ns)};
  }
  kept_ = false;
}

task<void> kept_adapter::give_back() { return finish_stop(nic_.stop()); }
task<void> kept_adapter::finish_stop(task<netvsc_memory> stopping) {
  const bool there = !nic_.idle();
  const netvsc_memory back = co_await std::move(stopping);
  if (there && nic_.idle()) {
    // Too much for one that was lost, which stops only once the bus has everything back; and then
    // withheld_pages() does not look at it.
    count_gone(back);
    lost_ = false;
  }
}

// Before a wait that only keep_going() can end.
void kept_adapter::check_kept() const noexcept {
  if (!kept_ && !lost_)
    panic("kept_adapter: outside of the machine's run() it would wait for ever");
}

io::outcome<void> kept_adapter::try_transmit(lease frame) {
  if (lost_)
    raise<io_failure>(guest_error::adapter_kept);
  if (nic_.running()) {
    try {
      return nic_.try_transmit(std::move(frame));
    } catch (const io_failure&) {
      // It ended with this frame: the next poll() sees it.
    }
  }
  ++frames_lost_;
  return {};
}

bool kept_adapter::poll_device() noexcept {
  const bool any = nic_.poll();
  waits_.wake();
  // Last, as what it resumes may destroy the object.
  return deliver() || any;
}

bool kept_adapter::deliver() noexcept {
  if (waiter_ == nullptr || !waiter_->finish())
    return false;
  receive_awaiter* const waiter = std::exchange(waiter_, nullptr);
  waiter->cancel_.unregister();
  waiter->handle_.resume();
  return true;
}

bool kept_adapter::receive_awaiter::finish() noexcept {
  if (canceled_ || card_->lost_)
    return true;
  auto taken = card_->nic_.try_receive(result_.buffer);
  while (taken && skips_long_ && taken->status == std::unexpected(io::error::message_too_long)) {
    result_.buffer = std::move(taken->buffer);
    taken = card_->nic_.try_receive(result_.buffer);
  }
  if (!taken)
    return false;
  result_ = std::move(*taken);
  return true;
}

bool kept_adapter::receive_awaiter::await_ready() noexcept {
  VTR_ASSERT(card_->waiter_ == nullptr);
  card_->check_kept();
  canceled_ = token_.requested();
  return finish();
}

void kept_adapter::receive_awaiter::await_suspend(std::coroutine_handle<> handle) noexcept {
  handle_ = handle;
  card_->waiter_ = this;
  cancel_.owner = this;
  // The next poll() ends it: a cancellation callback resumes nothing.
  token_.register_callback(cancel_, [](io::cancel_registration* registration) noexcept {
    static_cast<cancel_type*>(registration)->owner->canceled_ = true;
  });
}

io::completion<std::size_t> kept_adapter::receive_awaiter::await_resume() {
  if (card_->lost_ && !canceled_) {
    result_.buffer.reset();
    raise<io_failure>(guest_error::adapter_kept);
  }
  return io::packet_received(std::move(result_));
}

kept_adapter::frame_awaiter kept_adapter::receive(io::cancel_token stop) {
  if (page_.capacity() == 0)
    page_ = vm_->pages(1); // more than a frame: this layer asks for an MTU of 1500
  page_.clear();
  return {*this, std::move(page_), stop};
}

std::optional<std::span<const std::byte>> kept_adapter::frame_awaiter::await_resume() {
  auto got = receive_.await_resume();
  kept_adapter& card = *receive_.card_;
  card.page_ = std::move(got.buffer);
  if (!got.status)
    return std::nullopt;
  return card.page_.bytes();
}

} // namespace vtr::hyperv
