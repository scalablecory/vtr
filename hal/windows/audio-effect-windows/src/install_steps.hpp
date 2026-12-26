// The order in which an effect is installed and removed (installation.hpp), apart from how each
// thing is done, so that a test can fail or end at every one of them.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vtr/audio_effect/installation.hpp>

namespace vtr::audio_effect::windows {
// How loud an output is.
struct volume {
  float level = 1; // of 1, as Windows' slider shows it
  bool muted = false;
  bool operator==(const volume&) const = default;
};

// What an installation writes down before it begins. It stays as long as the effect does.
struct journal {
  bool whole = false; // the installation came to its end
  std::string card;   // the path of the output's interface, which stays the same
  volume was;         // of the output, before the first step
};

// Whether the effect was in the audio engine when silence was played.
enum class trial : std::uint8_t { heard, not_heard, not_opened };

// What the steps do to a computer. Each call may throw `io_failure` (`install_error::windows`).
// Each that takes something back does no harm where nothing is, does as much as it can before it
// throws, and does not need what others do.
class computer {
public:
  virtual std::optional<journal> read_journal() = 0;
  virtual void write_journal(const journal&) = 0;
  virtual void erase_journal() = 0;

  virtual void copy_program() = 0; // to its folder, and the package's files below that
  virtual void erase_program() = 0;
  virtual void erase_package_files() = 0;
  virtual void list_program() = 0; // under "Installed apps"
  virtual void unlist_program() = 0;

  virtual void sign() = 0;       // makes the certificate, whose key goes before this returns
  virtual void forget_key() = 0; // which a script that was cut off left
  virtual void trust() = 0;      // the certificate that `sign` made
  virtual void distrust() = 0;

  virtual void add_effect() = 0;
  virtual void add_card() = 0;
  virtual void remove_card() = 0; // the package; whether or not the card is there
  virtual void remove_effect() = 0;
  // Takes what the package left out of the keys of every card that has something of it, and
  // starts these cards again.
  virtual void clean_cards() = 0;

  // Of the output at a card's interface; nothing if it does not come back within some seconds.
  virtual std::optional<volume> read_volume(const std::string& card) = 0;
  // Nothing if the output does not come back: `try_it` then finds that it cannot be opened.
  virtual void set_volume(const std::string& card, const volume&) = 0;
  virtual trial try_it(const std::string& card) = 0;
  // What a listener has set, on every output. Only while the effect is in the cards' keys.
  virtual void forget_settings() = 0;

protected:
  ~computer() = default;
};

// Installs for the output at the interface `card`. If a step fails, all of them are taken back,
// and `failed` says which it was. Throws as `installation::install`.
install_end install_on(computer&, const std::string& card, const install_progress&,
                       install_step& failed);
// Takes everything back. Throws: `io_failure` (`left_over`) when a part of it failed; the journal
// then stays.
void remove_from(computer&, const install_progress&, install_step& failed);
} // namespace vtr::audio_effect::windows
