// contour.exe with an administrator's rights: how it starts itself so, how what that one says
// comes back, and how it keeps from what other programs of the same user could have prepared.
//
// The second one has no window. It writes into a pipe of the first, whose handle it takes from
// there, and reads nothing from it: the first one could be another program than it seems. The
// pipe has room for all that is ever said, so that nobody can stop an installation half-way by
// not reading.
#pragma once
#include <functional>
#include <string>
#include <vector>

namespace elevation {
// Before anything else in the program: DLLs come from Windows' own folder only, and the current
// folder is that one. With an administrator's rights, also the environment is made anew, of
// what Windows says and not of what the user's registry does.
void start_safely(bool administrator);

// Runs this program again with an administrator's rights, which Windows asks for, and gives
// `said` what it says. Returns its status, or -1 if Windows was not allowed to.
int run_again(const std::vector<std::string>& words,
              const std::function<void(const std::string&)>& said);

// In the program that was started so, whose first words are `for_word`, the number of the other
// one and that of the pipe there.
inline constexpr const char* for_word = "--for";
class speaker {
public:
  speaker(const std::string& process, const std::string& pipe) noexcept;
  ~speaker();
  speaker(const speaker&) = delete;
  void say(const std::string& text) noexcept; // lost when the other one is gone

private:
  void* pipe_ = nullptr;
};
} // namespace elevation
