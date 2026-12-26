// The sentences of an installation and a removal; contract in contour_install.hpp.
#include "contour_install.hpp"

#include <cstdio>
#include <vtr/audio_effect/running.hpp>

namespace contour_command {
namespace {
namespace fx = vtr::audio_effect;
using fx::install_error;
using fx::install_step;
using std::string;

constexpr const char* what_it_does =
    "\n"
    "- More bass and treble for what programs play there through Windows. A program that\n"
    "  takes the sound card for itself passes it by. Copy-protected films were not tried.\n"
    "- It becomes a part of the sound card's driver. All sound stops for some seconds. A\n"
    "  program that plays then may stay silent until you close it and open it again.\n"
    "- To Windows the output is a new one then. Its volume stays; other settings of it\n"
    "  may be lost, and it may have to be chosen again. Removing Contour does the same.\n"
    "- Windows' own effects for this output are off until Contour is removed.\n"
    "- Windows wants a signature. A certificate is made on this computer, trusted for\n"
    "  some seconds, and deleted.\n"
    "- So far this was tried in a virtual machine only, not with a real sound card.\n";
constexpr const char* how_to_undo =
    "\n"
    "To undo it: \"contour remove\", or Contour under \"Installed apps\" in Windows'\n"
    "settings. If there is no sound: the same, then restart the computer.\n";
constexpr const char* permission =
    "Windows will ask for an administrator's permission, and call the maker unknown.\n";

// What takes some seconds.
void tell(install_step step, bool removes, computer& on) {
  switch (step) {
  case install_step::signing:
    if (!removes)
      on.say("Making and using the certificate ...\n");
    return;
  case install_step::card:
    on.say(removes ? "Taking it out of the sound card's driver ...\n"
                   : "Adding it to the sound card's driver ...\n");
    return;
  case install_step::heard:
    if (!removes)
      on.say("Playing silence, to see whether Windows runs it ...\n");
    return;
  default:
    return;
  }
}

constexpr const char* name_of(install_step step) {
  switch (step) {
  case install_step::journal:
    return "journal";
  case install_step::program:
    return "program";
  case install_step::listed:
    return "installed apps";
  case install_step::signing:
    return "certificate";
  case install_step::trust:
    return "trust";
  case install_step::effect:
    return "effect";
  case install_step::card:
    return "sound card";
  case install_step::cleaned:
    return "clean-up";
  case install_step::volume:
    return "volume";
  case install_step::heard:
    return "check";
  }
  return "?";
}
// For whoever can help: where it was, and Windows' number for it.
string where(computer& on) {
  const trouble its = on.last_trouble();
  char number[32];
  std::snprintf(number, sizeof number, "0x%08X", static_cast<unsigned>(its.code));
  return string("(step: ") + name_of(its.step) +
         (its.code != 0 ? string("; Windows: ") + number : "") + ")\n";
}
string restart_of(computer& on) {
  return on.last_trouble().wants_restart ? "Windows asks for a restart to finish this.\n" : "";
}

answer refused(const vtr::failure& e, computer& on) {
  if (e.is(install_error::installed))
    return {1, "Contour is on an output already, and it can be on one at a time. Remove it there "
               "first: \"contour remove\".\n"};
  if (e.is(install_error::makers_effects))
    return {1, "Nothing was changed: this sound card has effects of its maker's, and with Contour "
               "beside them one of the two could not be heard.\n"};
  if (e.is(install_error::other_card))
    return {1, "Nothing was changed: Contour goes onto sound cards and USB devices. Bluetooth and "
               "virtual outputs were not tried.\n"};
  if (e.is(install_error::windows))
    return {1, "It did not work, and all of it was taken back. " + where(on) + restart_of(on)};
  if (e.is(install_error::not_heard))
    return {1, "Windows took Contour and then played without it, so all of it was taken back.\n" +
                   restart_of(on)};
  if (e.is(install_error::left_over))
    return {1, "Something of Contour could not be removed. " + where(on) +
                   "Restart the computer, and then type \"contour remove\".\n"};
  return {1, string("Nothing was changed: ") + e.what() + ".\n"};
}
constexpr const char* not_wanted = "Nothing was changed.\n";
} // namespace

answer install(const fx::output& at, bool asks, computer& on) {
  try {
    const fx::install_look look = on.look(at);
    if (at.format.rate != 0) {
      const fx::running<contour_effect> trial(at.format.form());
      if (const auto* why = trial.refused())
        return {1, string("Nothing was changed: Contour could not be heard here: ") +
                       describe(*why) + ".\n"};
    }
    const bool may = on.may();
    if (asks) {
      on.say("Contour will be added to this output of Windows:\n\n  " + at.name + "\n" +
             what_it_does +
             (look.makers_effects ? "- The sound card's own effects stay on beside it.\n" : "") +
             how_to_undo + (may ? "" : permission) + "\nInstall Contour? [y/N] ");
      if (!on.says_yes())
        return {1, not_wanted};
    }
    if (!may)
      return on.as_administrator({"install", "--yes", "--output-id", at.id});
    const fx::install_end end = on.install(at, [&](install_step step) { tell(step, false, on); });
    if (end == fx::install_end::not_tried)
      return {0, "Contour is installed, but it was not heard yet: the output could not be opened. "
                 "A program may have it for itself. Play something, and then type \"contour "
                 "status\".\n" +
                     restart_of(on)};
    return {0, "Contour is on: Windows runs it. \"contour help\" shows its knobs. The program is "
               "in the folder Contour of Program Files now, so this file is no longer needed.\n" +
                   restart_of(on)};
  } catch (const vtr::failure& e) {
    return refused(e, on);
  }
}

answer remove(bool asks, computer& on) {
  try {
    if (!on.is_there())
      return {0, "Contour is not installed on this computer.\n"};
    const bool may = on.may();
    if (asks) {
      on.say(
          string("Contour, its settings and its program will be removed.\n"
                 "\n"
                 "All sound stops for some seconds. A program that plays then may stay silent\n"
                 "until you close it and open it again. To Windows the output is a new one once\n"
                 "more: its volume stays, and other settings of it may be lost. Windows' own\n"
                 "effects for it come back.\n") +
          (may ? "" : permission) + "\nRemove Contour? [y/N] ");
      if (!on.says_yes())
        return {1, not_wanted};
    }
    if (!may)
      return on.as_administrator({"remove", "--yes"});
    on.remove([&](install_step step) { tell(step, true, on); });
    return {0, "Contour is removed.\n" + restart_of(on)};
  } catch (const vtr::failure& e) {
    return refused(e, on);
  }
}
} // namespace contour_command
