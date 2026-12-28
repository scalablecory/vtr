// A few notes that nobody else may read, in a file that opens with a passphrase: `crypto_vault add`
// takes one more, and `crypto_vault` shows them. There is no key to keep, and none to steal.
#include <algorithm>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <optional>
#include <print>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vtr/core/output.hpp>
#include <vtr/crypto/passphrase_box.hpp>
#include <vtr/random/system.hpp>
#include <vtr/secrets/system.hpp>

using namespace vtr;
using random::system_source;

// guide: open
// The notes as text, a line for each, and the box that locks them again without a second wait.
struct vault {
  crypto::passphrase_box box;
  secrets::bytes notes;
};

std::optional<vault> unlock(std::span<const std::byte> locked, system_source& chance) {
  const auto words = secrets::ask_passphrase("Your passphrase: ");
  auto opened = crypto::passphrase_box::open(words, "notes", locked, chance);
  if (!opened) {
    std::println("{}", describe(opened.error().why));
    return std::nullopt;
  }
  vault mine{opened->box, secrets::bytes(opened->content)};
  crypto::wipe(opened->content); // `notes` is erased when it goes; this would not be
  return mine;
}
// guide: end

// guide: make
vault make_vault(const std::string& file, system_source& chance) {
  std::println("There is no vault yet. I make one: {}", file);
  std::println("Nobody can bring a forgotten passphrase back, and without it the notes are lost.");
  const auto words = secrets::ask_new_passphrase("A passphrase for it: ");
  return {crypto::passphrase_box::make(words, crypto::argon2_cost::half_a_second(), chance), {}};
}
// guide: end

// The file, or nothing when there is no vault yet. One on a stick that is not plugged in is there,
// and a new one in its place would hide it.
std::optional<secrets::kept> find_vault(const std::string& file) {
  auto kept = secrets::read(file, secrets::any_size);
  if (!kept && std::filesystem::is_symlink(file))
    throw std::runtime_error("this is a link, and what it leads to is not there now");
  return kept;
}

// guide: add
int add(const std::string& file, system_source& chance) {
  const auto mine = secrets::lock(file); // one at a time, until this returns
  if (!mine) {
    std::println("another window is changing the vault");
    return 1;
  }
  // Only a file that is not there is a new vault. One that is empty was lost, and is refused.
  const auto kept = find_vault(file);
  const auto open = kept ? unlock(kept->content, chance) : make_vault(file, chance);
  if (!open)
    return 1;
  const auto note = secrets::ask_passphrase("The note (it is not shown): ");
  if (note.empty()) {
    std::println("nothing was typed, so nothing is changed");
    return 1;
  }
  const std::size_t before = open->notes.size();
  secrets::bytes notes = open->notes.resized(before + note.size() + 1);
  std::ranges::copy(note, notes.begin() + before);
  notes.data()[notes.size() - 1] = std::byte{'\n'};
  const auto locked = open->box.lock({.name = "notes", .content = notes});
  if (kept)
    secrets::replace(file, locked, secrets::if_possible);
  else // refuses, if a vault came back while somebody typed: from a backup, or another computer
    secrets::make(file, locked, secrets::if_possible);
  std::println("The note is in the vault.");
  return 0;
}
// guide: end

int show(const std::string& file, system_source& chance) {
  const auto kept = find_vault(file);
  if (!kept) {
    std::println("There is no vault yet: `crypto_vault add` makes one.");
    return 1;
  }
  const auto open = unlock(kept->content, chance);
  if (!open)
    return 1;
  std::print("{}", open->notes.text());
  return 0;
}

int main(int argc, char** argv) {
  const std::string_view what = argc == 2 ? argv[1] : "";
  if (argc > 2 || (argc == 2 && what != "add")) {
    std::println(stderr, "usage: {} [add]", argv[0]); // a note on this line would be seen by others
    return 2;
  }
  std::string file = "the vault";
  try {
    file = secrets::path_for("crypto_vault", "notes.vault"); // from whatever folder it is started
    system_source chance;
    return end_of_output(what == "add" ? add(file, chance) : show(file, chance));
  } catch (const std::exception& e) { // a file, an answer, or no memory
    std::println("{}: {}", file, e.what());
    return 1;
  }
}
