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
// A host that took an adapter away need not say when it is done with the memory. The next one gets
// other memory then, up to so many times what one needs.
constexpr std::size_t sets_withheld_max = 4;

constexpr std::size_t pages_for(std::size_t bytes) noexcept {
  return (bytes + shared_page_bytes - 1) / shared_page_bytes;
}

} // namespace

kept_adapter::kept_adapter(guest& vm, adapter_options options) noexcept
    : vm_(&vm), options_(options), nic_(vm.loop(), vm.bus(), vm.interrupts()),
      why_(describe(guest_error::no_adapter)) {
  VTR_ASSERT(options.valid());
}

netvsc_slots kept_adapter::slots() const noexcept {
  return netvsc_slots::most(options_.ring_pages * shared_page_bytes,
                            options_.receive_pages * shared_page_bytes);
}
std::size_t kept_adapter::pages_needed() const noexcept {
  return 2 * options_.ring_pages + options_.receive_pages + pages_for(slots().work_bytes()) +
         pages_for(slots().record_bytes());
}

const char* kept_adapter::why_gone() const noexcept {
  if (lost_)
    return describe(guest_error::adapter_kept);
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

// A conversion boundary (decision 0096 item 17): a failure becomes why_, and the next try.
task<void> kept_adapter::keep(io::cancel_token stop) {
  exec::executor& loop = vm_->loop();
  time::duration pause = first_pause;
  while (!stop.requested()) {
    const time::instant began = loop.now();
    try {
      const auto offer =
          co_await vm_->bus().wait_offer(network_class, 0, time::instant::max(), stop);
      if (offer)
        co_await serve(*offer, stop);
    } catch (const vtr::failure& why) {
      silent_ = why.is(error::host_timeout);
      why_ = why.what();
      if (silent_)
        why_ = describe(guest_error::adapter_silent);
      else if (why.is(error::channel_ended) || why.is(error::offer_gone))
        why_ = describe(guest_error::adapter_gone);
    }
    if (stop.requested())
      co_return; // stop() gives the memory back
    try {
      (void)co_await nic_.stop();
    } catch (const vtr::failure& why) {
      lost_ = why.is(error::host_timeout);
    }
    if (lost_)
      co_return;
    if (loop.now() - began >= longest_pause)
      pause = first_pause;
    do {
      (void)co_await loop.sleep_for(pause, stop);
      pause = {std::min(2 * pause.ns, longest_pause.ns)};
    } while (vm_->bus().withheld_pages() >= sets_withheld_max * pages_needed() &&
             !stop.requested());
  }
}

task<void> kept_adapter::stop() { (void)co_await nic_.stop(); }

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

bool kept_adapter::poll() noexcept {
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
  if (!taken)
    return false;
  result_ = std::move(*taken);
  return true;
}

bool kept_adapter::receive_awaiter::await_ready() noexcept {
  VTR_ASSERT(card_->waiter_ == nullptr);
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

} // namespace vtr::hyperv
