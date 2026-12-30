// What the servers of all cores at one port say as one.
#include <vtr/web/detail/many_cores.hpp>

namespace vtr::web::detail {

namespace {
bool takes_one(std::atomic<unsigned>& of, unsigned most) noexcept {
  unsigned seen = of.load(std::memory_order_relaxed);
  while (seen < most)
    if (of.compare_exchange_weak(seen, seen + 1, std::memory_order_relaxed))
      return true;
  return false;
}
} // namespace
bool server_of_all::takes_place(unsigned most) noexcept { return takes_one(running_, most); }
bool server_of_all::takes_connection(unsigned most) noexcept {
  return takes_one(connections_, most);
}
bool server_of_all::all_end() const noexcept {
  return state_.with([](const state& it) { return it.here == it.ending.came; });
}
void server_of_all::leads_to(const line& page) noexcept {
  state_.with([&](state& it) { it.page = page; });
}
line server_of_all::page() const noexcept {
  return state_.with([](const state& it) { return it.page; });
}

core_of_server::core_of_server(server_of_all& all, teller who) noexcept : all_(&all), who_(who) {
  all_->state_.with([&](state& it) {
    leads_ = !std::exchange(it.led, true);
    ++it.here;
    // A server that is opened again while others go on has an end of its own to tell.
    for (server_of_all::step* const each : {&it.ending, &it.waiting})
      if (each->came == 0)
        each->told = false;
  });
}
core_of_server::~core_of_server() {
  all_->state_.with([&](state& it) {
    --it.here;
    if (ready_)
      --it.ready;
    if (leads_)
      it.led = false;
    take_back(it.ending, ending_);
    take_back(it.waiting, waiting_);
    tell_steps(it); // the others may have waited for this one
    if (it.untold != 0 && !it.tells_later) {
      it.untold = 0;
      hears(it.last_untold.view());
    }
  });
}

void core_of_server::tell(std::string_view text) noexcept {
  all_->state_.with([&](state&) { hears(text); });
}

void core_of_server::tell_ready(state& it, const line& where) const noexcept {
  if (where.view().empty())
    return;
  line out = where;
  out << ", on ";
  if (it.ready != all_->cores_)
    out << std::uint64_t{it.ready} << " of ";
  out << std::uint64_t{all_->cores_} << (all_->cores_ == 1 ? " core" : " cores");
  hears(out.view());
}
bool core_of_server::ready(const line& where) noexcept {
  return all_->state_.with([&](state& it) {
    ready_ = true;
    ++it.ready;
    if (it.told_ready)
      return false;
    if (it.ready == all_->cores_) {
      it.told_ready = it.settled = true;
      tell_ready(it, where);
      return false;
    }
    return it.ready == 1;
  });
}
void core_of_server::late(const line& where) noexcept {
  all_->state_.with([&](state& it) {
    it.settled = true;
    if (!it.told_ready)
      tell_ready(it, where);
  });
}
bool core_of_server::moved(const line& where) noexcept {
  return all_->state_.with([&](state& it) {
    if (!it.settled)
      return false;
    if (leads_)
      tell_ready(it, where);
    return true;
  });
}

std::optional<time::instant> core_of_server::failed(std::string_view method,
                                                    std::string_view target,
                                                    const std::exception* thrown,
                                                    time::instant now) noexcept {
  return all_->state_.with([&](state& it) -> std::optional<time::instant> {
    if (now >= it.quiet_until && !it.tells_later) {
      it.quiet_until = now + time::seconds(1);
      hears(failure_line(method, target, thrown, std::exchange(it.untold, 0)).view());
      return {};
    }
    it.last_untold = failure_line(method, target, thrown, it.untold++);
    if (std::exchange(it.tells_later, true))
      return {};
    return it.quiet_until;
  });
}
void core_of_server::failed_later(time::instant now) noexcept {
  all_->state_.with([&](state& it) {
    it.tells_later = false;
    it.untold = 0;
    it.quiet_until = now + time::seconds(1);
    hears(it.last_untold.view());
  });
}
void core_of_server::cannot_wait() noexcept {
  all_->state_.with([](state& it) { it.tells_later = false; });
}

bool core_of_server::tells_full(bool of_descriptors, time::instant now) noexcept {
  return all_->state_.with([&](state& it) {
    time::instant& quiet = it.quiet_of_full[of_descriptors ? 0 : 1];
    if (!it.settled || now < quiet)
      return false;
    quiet = now + time::hours(1);
    return true;
  });
}
bool core_of_server::tells_name(time::instant now, time::duration between) noexcept {
  return all_->state_.with([&](state& it) {
    if (now < it.quiet_of_names)
      return false;
    it.quiet_of_names = now + between;
    return true;
  });
}

void core_of_server::ends_alone(std::string_view name) noexcept {
  all_->state_.with([&](state& it) {
    const bool is_last = it.here == it.ending.came + 1;
    if (is_last || (std::exchange(it.told_alone, true) && name.empty()))
      return;
    line out;
    out << "the program ended its server on one core, and others may still serve";
    if (!name.empty())
      out << ", but the name " << name << ".local is no longer answered";
    out << ": net.core().end_all() ends it on all";
    hears(out.view());
  });
}
void core_of_server::ending(unsigned running, unsigned arriving, bool by_key) noexcept {
  all_->state_.with([&](state& it) {
    ending_ = {.came = 1, .running = running, .arriving = arriving};
    ++it.ending.came;
    it.ending.running += running;
    it.ending.arriving += arriving;
    it.by_key |= by_key;
    tell_steps(it);
  });
}
void core_of_server::waiting(unsigned running) noexcept {
  all_->state_.with([&](state& it) {
    waiting_ = {.came = 1, .running = running};
    ++it.waiting.came;
    it.waiting.running += running;
    tell_steps(it);
  });
}
void core_of_server::take_back(server_of_all::step& of, server_of_all::step& mine) const noexcept {
  of.came -= mine.came;
  of.running -= mine.running;
  of.arriving -= mine.arriving;
  mine = {};
}
void core_of_server::tell_steps(state& it) const noexcept {
  const auto is_due = [&](server_of_all::step& at) {
    return it.here != 0 && at.came == it.here && !std::exchange(at.told, true);
  };
  if (is_due(it.ending) && it.ending.running + it.ending.arriving != 0)
    hears(ending_line(it.ending.running, it.ending.arriving, it.by_key).view());
  if (is_due(it.waiting) && it.waiting.running != 0)
    hears(waiting_line(it.waiting.running).view());
}

line made_on_each_line(std::string_view type) noexcept {
  line out;
  out << "net::run_on_every_core was not given this object: " << type.substr(0, most_of_a_type)
      << ". Give it there, a global one too: a sync::guarded for all cores, or net::one_each if "
         "each is to have its own; or make it const";
  return out;
}

} // namespace vtr::web::detail
