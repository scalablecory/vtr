// The adapter with a channel for each core that comes back (kept_lanes.hpp): what it has beside
// detail/kept_adapter_impl.hpp. Its adapters live as long as the cores of one program do.
#include <algorithm>
#include <cstdint>
#include <new>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/hyperv/detail/kept_adapter_impl.hpp>
#include <vtr/hyperv/kept_lanes.hpp>

namespace vtr::hyperv {

namespace detail {

further_lanes::~further_lanes() {
  while (count_ != 0)
    lanes_[--count_].~netvsc_further();
}

void further_lanes::make(guest& vm, const core_crew& all) {
  VTR_ASSERT(room_.empty());
  // A lane on its own cache lines: its core and the first write to it.
  static_assert(alignof(netvsc_further) <= shared_page_bytes);
  const std::size_t others = all.most - 1;
  const std::size_t bells = (all.most * sizeof(bell) + alignof(netvsc_further) - 1) /
                            alignof(netvsc_further) * alignof(netvsc_further);
  room_ = vm.pages(pages_for(bells + others * sizeof(netvsc_further)));
  bells_ = reinterpret_cast<bell*>(room_.storage());
  for (std::size_t core = 0; core < all.most; ++core)
    ::new (static_cast<void*>(bells_ + core)) bell{all.ring, all.board, core};
  lanes_ = reinterpret_cast<netvsc_further*>(room_.storage() + bells);
  for (; count_ < others; ++count_)
    ::new (static_cast<void*>(lanes_ + count_)) netvsc_further(vm.loop(), ring_of(0));
}

core_ring further_lanes::ring_of(std::size_t core) const noexcept {
  return {[](void* context) noexcept {
            const bell& it = *static_cast<const bell*>(context);
            it.ring(it.board, it.core);
          },
          bells_ + core};
}

namespace {
// Hands a request on, for as long as it lives.
struct also : io::cancel_registration {
  also(io::cancel_token from, io::cancel_source& to) noexcept : to_(&to) {
    if (from.requested())
      to.request_cancel();
    else
      from.register_callback(*this, [](io::cancel_registration* self) noexcept {
        static_cast<also*>(self)->to_->request_cancel();
      });
  }
  also(const also&) = delete;
  also& operator=(const also&) = delete;
  ~also() { unregister(); }
  io::cancel_source* to_;
};
struct while_here {
  bool* it;
  explicit while_here(bool& flag) noexcept : it(&flag) { flag = true; }
  while_here(const while_here&) = delete;
  while_here& operator=(const while_here&) = delete;
  ~while_here() { *it = false; }
};
} // namespace

} // namespace detail

// --- the first core's calls --------------------------------------------------------------------

template <class Nic>
void basic_kept_adapter<Nic>::shares_out(const core_crew& all)
  requires several
{
  VTR_ASSERT(!crew_.now && all.cores >= 1 && all.cores <= all.most);
  if (all.most > 1 && crew_.lanes.all().empty()) {
    crew_.lanes.make(*vm_, all);
    nic_.takes(crew_.lanes.all());
  }
  VTR_ASSERT(all.cores <= crew_.lanes.all().size() + 1);
  for (std::size_t core = all.cores; core <= crew_.lanes.all().size(); ++core)
    stay_out(core);
  crew_.now = all;
  crew_.end.emplace();
  crew_.stops_refused = 0;
  // It is on its way, so nobody is told meanwhile that there is none.
  asking_ = asking_ || vm_->bus().find_offer(network_class).has_value();
  waits_.wake();
}

template <class Nic>
void basic_kept_adapter<Nic>::take_lanes_back() noexcept
  requires several
{
  crew_.end->request_cancel();
}

template <class Nic>
bool basic_kept_adapter<Nic>::adapter_ended() const noexcept
  requires several
{
  return !crew_.now || (crew_.end->requested() && !crew_.at_work);
}

template <class Nic>
bool basic_kept_adapter<Nic>::lanes_back() const noexcept
  requires several
{
  return adapter_ended() && nic_.lanes_returned();
}

template <class Nic>
void basic_kept_adapter<Nic>::cores_left() noexcept
  requires several
{
  VTR_ASSERT(lanes_back());
  nic_.cores_left();
  asking_ = false;
  crew_.end.reset();
  crew_.now.reset();
}

template <class Nic>
std::optional<std::size_t> basic_kept_adapter<Nic>::waits_for() const noexcept
  requires several
{
  return nic_.waits_for();
}

template <class Nic>
std::uint64_t basic_kept_adapter<Nic>::frames_of(std::size_t core) const noexcept
  requires several
{
  const netvsc_stats& its = core == 0 ? nic_.stats() : crew_.lanes.all()[core - 1].stats();
  return its.received + its.sent;
}

template <class Nic>
std::uint64_t basic_kept_adapter<Nic>::groups_on_lanes() const noexcept
  requires several
{
  std::uint64_t all = 0;
  for (const netvsc_further& each : crew_.lanes.all())
    all += each.to_groups();
  return all;
}

// --- another core's ----------------------------------------------------------------------------

template <class Nic>
netvsc_further& basic_kept_adapter<Nic>::lane(std::size_t core) noexcept
  requires several
{
  return crew_.lanes.all()[core - 1];
}

template <class Nic>
void basic_kept_adapter<Nic>::join(std::size_t core, exec::executor& loop,
                                   vmbus_interrupts& interrupts, std::uint32_t vp) noexcept
  requires several
{
  lane(core).join({&loop, &interrupts, vp, crew_.lanes.ring_of(core)});
}

template <class Nic>
void basic_kept_adapter<Nic>::stay_out(std::size_t core) noexcept
  requires several
{
  lane(core).stay_out();
}

// --- its own -----------------------------------------------------------------------------------

template <class Nic>
std::size_t basic_kept_adapter<Nic>::most_receive_pages() const noexcept
  requires several
{
  return std::min(options_.receive_pages * crew_.now->cores,
                  netvsc_receive_buffer_max / shared_page_bytes);
}

template <class Nic>
netvsc_spread_config basic_kept_adapter<Nic>::spread() noexcept
  requires several
{
  return {.key = crew_.now->key,
          .slots = slots(),
          .ring_bytes = 2 * options_.ring_pages * shared_page_bytes,
          .out_ring_bytes = options_.ring_pages * shared_page_bytes,
          .pages = [](void* self, std::size_t bytes) noexcept -> lease {
            try {
              return static_cast<basic_kept_adapter*>(self)->vm_->pages(detail::pages_for(bytes));
            } catch (const out_of_space&) { // that core goes without
              return {};
            }
          },
          .context = this,
          .cores = static_cast<std::uint16_t>(crew_.now->cores)};
}

// One after another the crews, each until its end or the machine's. A crew's coroutine may find no
// memory: the machine stays on the bus, where the crew's network waits, and it is tried again.
template <class Nic>
task<void> basic_kept_adapter<Nic>::keep_crews(io::cancel_token stop)
  requires several
{
  const detail::while_here kept(kept_);
  silent_ = false; // a new time on the bus: the host owes nothing
  pages_gone_ = 0;
  while (!stop.requested() && !lost_) {
    const auto wanted = [this]() noexcept { return crew_.now && !crew_.end->requested(); };
    (void)co_await waits_.until(vm_->loop(), wanted, time::instant::max(), stop);
    if (!wanted())
      continue;
    const detail::while_here working(crew_.at_work);
    io::cancel_source either;
    const detail::also by_crew(crew_.end->token(), either), by_machine(stop, either);
    std::optional<task<void>> serving;
    try {
      serving.emplace(keep_adapters(either.token(), stop));
    } catch (const vtr::failure& why) {
      ended(why);
    }
    if (serving)
      co_await std::move(*serving);
    else
      (void)co_await vm_->loop().sleep_for(detail::first_pause, either.token());
  }
}

template class basic_kept_adapter<netvsc_lanes>;

} // namespace vtr::hyperv
