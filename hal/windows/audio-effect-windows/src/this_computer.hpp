// The computer that an effect is installed on (install_steps.hpp), by Windows' own calls: its
// driver installation, its registry, its lists of certificates and its audio interfaces.
//
// It runs with an administrator's rights, on a computer whose other programs may be hostile and
// have the rights of the same user. So nothing that such a program can write decides what runs
// or what is installed: no path comes out of the environment or the current folder, PowerShell
// is started by its full path with an environment made here, and every file that is given to
// Windows lies below Program Files, written from this program's own memory.
//
// Its parts are in this_computer_*.cpp.
#pragma once
#include "devices.hpp"
#include "driver_package.hpp"
#include "install_steps.hpp"

#include <span>
#include <string>
#include <vector>

namespace vtr::audio_effect::windows {
// The interface of a sound card that an output is behind, as CfgMgr32 names it; empty if there
// is none: a virtual output, or one that went away.
[[nodiscard]] std::string card_of(const std::string& output_id);
// What an extension of the card's driver has to name, and what is in its keys now. Throws:
// `state_conflict` (`install_error::other_card`).
[[nodiscard]] card_place read_place(const std::string& card);

// The programs' folder of Windows and its own, neither from the environment. Throw `io_failure`
// (`install_error::windows`).
[[nodiscard]] std::wstring program_files();
[[nodiscard]] std::wstring system_folder();

// What the class below does for one effect. One thread uses it.
class this_computer final : public computer {
public:
  this_computer(package_names names, std::string version, std::span<const std::byte> dll)
      : names_(std::move(names)), version_(std::move(version)), dll_(dll) {}

  // Where `copy_program` writes the card's package for.
  void aim_at(card_place at) { place_ = std::move(at); }
  [[nodiscard]] bool has_packages(); // of this effect, in Windows' store of drivers
  // Whether something is in the program's folder that no installation of this effect put there.
  [[nodiscard]] bool folder_is_anothers() const;

  std::optional<journal> read_journal() override;
  void write_journal(const journal&) override;
  void erase_journal() override;
  void copy_program() override;
  void erase_program() override;
  void erase_package_files() override;
  void list_program() override;
  void unlist_program() override;
  void sign() override;
  void forget_key() override;
  void trust() override;
  void distrust() override;
  void add_effect() override;
  void add_card() override;
  void remove_card() override;
  void remove_effect() override;
  void clean_cards() override;
  std::optional<volume> read_volume(const std::string& card) override;
  void set_volume(const std::string& card, const volume&) override;
  trial try_it(const std::string& card) override;
  void forget_settings() override;

  [[nodiscard]] const package_names& names() const noexcept { return names_; }
  [[nodiscard]] std::uint32_t code() const noexcept { return code_; }
  [[nodiscard]] bool wants_restart() const noexcept { return restart_; }

private:
  // Keeps the first number of Windows' that is not 0, and throws.
  [[noreturn]] void fail(std::uint32_t code);
  // For calls that return whether they did it, and leave a number.
  void need(bool done) {
    if (!done)
      fail(GetLastError());
  }
  // For calls that return the number, of the registry above all.
  void need_none(LSTATUS code) {
    if (code != ERROR_SUCCESS)
      fail(static_cast<std::uint32_t>(code));
  }

  [[nodiscard]] std::wstring folder() const;         // of the program
  [[nodiscard]] std::wstring install_folder() const; // of what is only for the installation
  [[nodiscard]] std::wstring journal_key() const;
  [[nodiscard]] std::wstring list_key() const;
  void write_file(const std::wstring& path, std::span<const std::byte> bytes);
  void run_powershell(const std::wstring& arguments);
  // Removes every package whose INF file had this name.
  void remove_package(const std::string& inf);
  void remove_components(); // the devices that Windows leaves of a package
  bool clean_keys(HKEY fx); // returns whether there was anything
  void restart(const std::wstring& device);

  package_names names_;
  std::string version_;
  std::span<const std::byte> dll_;
  card_place place_;
  std::uint32_t code_ = 0;
  bool restart_ = false;
  std::uint64_t since_ = 0; // when the card got the effect: an older mark is not of this one
};
} // namespace vtr::audio_effect::windows
