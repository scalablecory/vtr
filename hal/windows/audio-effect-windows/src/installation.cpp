// Who may install, and where; contract in vtr/audio_effect/installation.hpp. The steps are in
// install_steps.cpp, and what each does in this_computer_*.cpp.
#include "this_computer.hpp"

#include <algorithm>
#include <memory>
#include <vtr/audio_effect/installation.hpp>

namespace vtr::audio_effect {
namespace {
using std::string;

// "0.1" as Windows writes a version: "0.1.0.0".
string four_numbers(const char* version) {
  string made = version;
  int points = 0;
  bool digit = false; // the last character was one
  for (const char c : made) {
    if (c == '.' ? !digit : (c < '0' || c > '9'))
      raise<invalid_argument>(errc::invalid_argument);
    points += c == '.';
    digit = c != '.';
  }
  if (!digit || points > 3 || made.size() > 23) // four numbers of five digits
    raise<invalid_argument>(errc::invalid_argument);
  for (; points < 3; ++points)
    made += ".0";
  return made;
}

// Windows 11 on an x64 processor: elsewhere, Windows' audio engine does not load an x64 DLL.
bool is_windows_11() {
  USHORT process = 0, machine = 0;
  if (IsWow64Process2(GetCurrentProcess(), &process, &machine) == 0 ||
      machine != IMAGE_FILE_MACHINE_AMD64)
    return false;
  // GetVersionEx says what a program's manifest names, and the registry what Windows is.
  wchar_t build[16];
  DWORD size = sizeof build;
  constexpr int first_11 = 22000;
  return RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",
                      L"CurrentBuildNumber", RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, build,
                      &size) == ERROR_SUCCESS &&
         _wtoi(build) >= first_11;
}
// Off and in evaluation, Smart App Control stops nothing.
bool has_app_control() {
  DWORD state = 0, size = sizeof state;
  return RegGetValueW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\CI\\Policy",
                      L"VerifiedAndReputablePolicyState", RRF_RT_REG_DWORD, nullptr, &state,
                      &size) == ERROR_SUCCESS &&
         state == 1;
}

// One installation or removal at a time on a computer. Given back when it goes.
class alone {
public:
  explicit alone(const string& folder)
      : is_(CreateMutexW(nullptr, FALSE, windows::wide("Global\\vtr " + folder).c_str())) {
    const DWORD got = is_ != nullptr ? WaitForSingleObject(is_, 0) : WAIT_FAILED;
    if (got != WAIT_OBJECT_0 && got != WAIT_ABANDONED) {
      if (is_ != nullptr)
        CloseHandle(is_);
      raise<state_conflict>(install_error::busy);
    }
  }
  ~alone() {
    ReleaseMutex(is_);
    CloseHandle(is_);
  }
  alone(const alone&) = delete;

private:
  HANDLE is_;
};
} // namespace

struct installation::inside {
  windows::this_computer computer;
  install_step failed = install_step::journal;
};

installation::installation(const package& of)
    : in_(new inside{.computer = {windows::package_names(of.about, of.id), four_numbers(of.version),
                                  of.dll}}) {}
installation::~installation() { delete in_; }

bool installation::may() {
  SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
  PSID administrators = nullptr;
  if (AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0,
                               0, 0, 0, 0, &administrators) == 0)
    return false;
  BOOL is = FALSE;
  const BOOL told = CheckTokenMembership(nullptr, administrators, &is);
  FreeSid(administrators);
  return told != 0 && is != 0;
}

bool installation::is_there() const {
  return in_->computer.read_journal().has_value() || in_->computer.has_packages();
}

namespace {
install_look look_at(const windows::card_place& place, const string& id) {
  install_look made;
  for (const auto& key : place.keys) {
    (void)windows::to_bring(key, id);
    made.makers_effects = made.makers_effects || windows::has_makers_effects(key, id);
  }
  return made;
}
} // namespace

install_look installation::look(const output& at) const {
  if (!is_windows_11())
    raise<state_conflict>(install_error::old_windows);
  if (has_app_control())
    raise<state_conflict>(install_error::app_control);
  if (const auto before = in_->computer.read_journal(); before && before->whole)
    raise<state_conflict>(install_error::installed);
  if (in_->computer.folder_is_anothers())
    raise<state_conflict>(install_error::folder_taken);
  return look_at(windows::read_place(windows::card_of(at.id)), in_->computer.names().id);
}

install_end installation::install(const output& at, const install_progress& progress) {
  (void)look(at);
  if (!may())
    raise<state_conflict>(install_error::no_right);
  const alone here(in_->computer.names().folder);
  windows::this_computer& computer = in_->computer;
  const string card = windows::card_of(at.id);
  // What is left of an installation that was cut off goes first: it is in the card's keys.
  if (const auto before = computer.read_journal(); before && !before->whole)
    windows::remove_from(computer, {}, in_->failed);
  windows::card_place place = windows::read_place(card);
  (void)look_at(place, computer.names().id);
  computer.aim_at(std::move(place));
  return windows::install_on(computer, card, progress, in_->failed);
}

void installation::remove(const install_progress& progress) {
  if (!may())
    raise<state_conflict>(install_error::no_right);
  const alone here(in_->computer.names().folder);
  windows::remove_from(in_->computer, progress, in_->failed);
}

install_step installation::failed_at() const noexcept { return in_->failed; }
std::uint32_t installation::windows_code() const noexcept { return in_->computer.code(); }
bool installation::wants_restart() const noexcept { return in_->computer.wants_restart(); }
} // namespace vtr::audio_effect
