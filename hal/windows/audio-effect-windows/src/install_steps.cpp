// The steps of an installation and of its removal; contract in install_steps.hpp.
#include "install_steps.hpp"

namespace vtr::audio_effect::windows {
namespace {
using step = install_step;

template <class Call>
bool succeeds(const Call& call) noexcept {
  try {
    call();
    return true;
  } catch (...) {
    return false;
  }
}

// The removal, whose parts are all tried, and the first step that failed. Each step is told once,
// before it, and done also when whoever is told throws.
// What it knows changes only outside of a `try`: Clang 20 for Windows can lose a value that is
// changed in one, on the way of a second exception (LLVM #230940).
class taking_back {
public:
  explicit taking_back(const install_progress& progress) : progress_(progress) {}
  template <class Part>
  void operator()(step of, const Part& part) noexcept {
    bool good = true;
    if (progress_ && last_ != of) { // several parts may be of one step
      last_ = of;
      good = succeeds([&] { progress_(of); });
    }
    good = succeeds(part) && good;
    if (!good && !failed_)
      failed_ = of;
  }
  [[nodiscard]] std::optional<step> failed() const noexcept { return failed_; }

private:
  const install_progress& progress_;
  std::optional<step> last_, failed_;
};

std::optional<step> take_back(computer& on, const install_progress& progress) {
  taking_back part(progress);
  // The trust first: it must not outlast anything that may go wrong.
  part(step::trust, [&] { on.distrust(); });
  part(step::signing, [&] { on.forget_key(); });
  const install_progress silent; // which outlives `reading`
  taking_back reading(silent);
  std::optional<journal> was;
  reading(step::journal, [&] { was = on.read_journal(); });
  if (reading.failed())
    return reading.failed(); // without it the volume would be lost; it can be tried again
  // Of an installation that was cut off, the volume from before it; else the one that is set now,
  // which is written down for a removal that is cut off itself.
  bool known = was.has_value();
  part(step::volume, [&] {
    if (!was || !was->whole)
      return;
    const auto now = on.read_volume(was->card);
    known = now.has_value();
    if (known)
      on.write_journal(*was = {.whole = false, .card = was->card, .was = *now});
  });
  part(step::card, [&] { on.forget_settings(); }); // which nobody can open without the keys
  // The keys before the package: Windows begins the card anew when it takes the package out, and
  // would make another output of what is still in the keys.
  part(step::card, [&] { on.clean_cards(); });
  part(step::card, [&] { on.remove_card(); });
  part(step::effect, [&] { on.remove_effect(); });
  part(step::volume, [&] {
    if (known)
      on.set_volume(was->card, was->was);
  });
  part(step::program, [&] { on.erase_package_files(); });
  // Each of these is needed to try again what is before it.
  if (!part.failed())
    part(step::program, [&] { on.erase_program(); });
  if (!part.failed())
    part(step::listed, [&] { on.unlist_program(); });
  if (!part.failed())
    part(step::journal, [&] { on.erase_journal(); });
  return part.failed();
}
} // namespace

install_end install_on(computer& on, const std::string& card, const install_progress& progress,
                       install_step& failed) {
  if (const auto before = on.read_journal()) {
    if (before->whole)
      raise<state_conflict>(install_error::installed);
    remove_from(on, {}, failed);
  }
  step now = step::journal;
  const auto begin = [&](step next) {
    now = next;
    if (progress)
      progress(next);
  };
  bool changed = false;
  install_error why = install_error::windows;
  try {
    begin(step::journal);
    journal its{.whole = false, .card = card, .was = {}};
    const auto was = on.read_volume(card);
    if (!was)
      raise<io_failure>(install_error::windows);
    its.was = *was;
    changed = true;
    on.write_journal(its);
    begin(step::program);
    on.copy_program();
    begin(step::listed);
    on.list_program();
    begin(step::signing);
    on.sign();
    begin(step::trust);
    on.trust();
    begin(step::effect);
    on.add_effect();
    begin(step::card);
    on.add_card();
    begin(step::cleaned);
    on.distrust();
    on.erase_package_files();
    begin(step::volume);
    on.set_volume(card, its.was);
    begin(step::heard);
    const trial tried = on.try_it(card);
    if (tried != trial::not_heard) {
      its.whole = true;
      on.write_journal(its);
      return tried == trial::heard ? install_end::heard : install_end::not_tried;
    }
    why = install_error::not_heard;
  } catch (...) {
    if (!changed) {
      failed = now;
      throw;
    }
  }
  // Not within the handler, as it throws and catches itself.
  failed = now;
  if (take_back(on, {}))
    raise<io_failure>(install_error::left_over);
  raise<io_failure>(why);
}

void remove_from(computer& on, const install_progress& progress, install_step& failed) {
  if (const auto at = take_back(on, progress)) {
    failed = *at;
    raise<io_failure>(install_error::left_over);
  }
}
} // namespace vtr::audio_effect::windows
