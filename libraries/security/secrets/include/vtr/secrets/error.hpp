// Why a secret was not read, kept or asked for. The texts are for whoever runs the program: what
// was seen, and what that person can do where one thing is right in every such case. A program says
// beside them which file it meant.
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::secrets {

// Beside each, the kind that is thrown with it, and its `errc` where that is not the kind's usual.
enum class error : std::uint8_t {
  not_there,       // state_conflict (not_found)
  already_there,   // state_conflict (exists)
  cannot_read,     // io_failure
  empty,           // malformed_data
  too_long,        // malformed_data
  nothing_to_keep, // invalid_argument
  others_can_use,  // state_conflict (authentication): this user's file, with rights for others
  given_to_others, // the same, where it looks as if somebody meant it
  somebody_elses,  // the same: another user's file, who is not the administrator
  folder_is_open,  // the same: others can put a file of theirs in its place
  no_rights_here,  // io_failure (unsupported)
  name_too_long,   // invalid_argument
  no_place,        // io_failure (unsupported)
  cannot_write,    // io_failure
  disk_full,       // out_of_space
  perhaps_lost,    // io_failure
  cannot_lock,     // io_failure (unsupported)
  no_answer,       // io_failure
  would_show,      // io_failure (unsupported)
  answer_too_long, // invalid_argument
  not_text,        // invalid_argument
  several_lines,   // invalid_argument
  not_the_same,    // invalid_argument
};

constexpr auto errors_of(error) noexcept {
  using enum error;
  return list_errors<error>(
      "secrets",
      {{not_there, "the file with the secret is not there"},
       {already_there, "a file of this name is there already, and was left as it is"},
       {cannot_read, "the file cannot be read: it may be somebody else's, a folder, a link that "
                     "leads nowhere or that this system cannot follow (as Windows cannot one that "
                     "Linux made), or another program keeps it to itself"},
       {empty, "the file with the secret is empty: take the copy, or remove the file if nothing "
               "was ever made with it"},
       {too_long, "the file is too long to be the secret"},
       {nothing_to_keep, "the secret is empty, so there is nothing to keep, and no file was made"},
       {others_can_use,
        "others on this computer can read or change the file with the secret. Take that right "
        "away: chmod 600 FILE, or on Windows icacls FILE /reset and then icacls FILE "
        "/inheritance:r /grant:r YOU:F. If it says the same again, the disk knows no rights: keep "
        "the file on another one"},
       {given_to_others,
        "others on this computer can read or change the file with the secret, and it looks as if "
        "somebody gave them that right. Where it is meant so, as for a service or in a container, "
        "the program can say it: with secrets::with_group for the file's group, or it takes the "
        "file as it is with secrets::read"},
       {somebody_elses,
        "the file with the secret belongs to another user of this computer, who can read and "
        "change it. Perhaps that user started the program before, or it runs with sudo now and "
        "did not then: start it as the same user each time, or have the administrator give the "
        "file to this one: chown USER FILE, or on Windows icacls FILE /setowner USER"},
       {folder_is_open,
        "others on this computer can write in the folder of the secret, or in that of a link to "
        "it, "
        "and so put a file of theirs in its place: keep it in a folder that is yours alone, and "
        "with sudo give the path without a link. Where the folder's group is meant to have it, as "
        "in a container's volume, the program can say so with secrets::with_group"},
       {no_rights_here,
        "this disk does not keep a file for one user alone, as a USB stick and some network drives "
        "do not, so others could read the secret: keep it on another disk"},
       {name_too_long, "the name of the file is too long for this disk"},
       {no_place, "the system does not say where this user's programs keep their files: HOME, or "
                  "on Windows LOCALAPPDATA, is not set"},
       {cannot_write, "the file cannot be written: its folder must be there and allow this "
                      "program to make files, and the disk must work"},
       {disk_full, "the disk is full, so nothing was kept"},
       {perhaps_lost, "the file is there, but the system does not say that it would still be there "
                      "after a power cut"},
       {cannot_lock,
        "two programs cannot take turns with the file here: its folder is not there, this program "
        "may not use it, or it lies on a disk that knows no locks"},
       {no_answer, "nothing was typed or given where the program asked for it"},
       {would_show, "this terminal would show the passphrase while it is typed, so it was not "
                    "asked for"},
       {answer_too_long, "the passphrase is longer than 1024 bytes, and was not taken"},
       {not_text, "a key was pressed, or something pasted, that is no letter: nothing was taken"},
       {several_lines, "several lines were pasted, and nothing of them was taken"},
       {not_the_same, "the passphrase was not typed twice the same, so nothing was made"}});
}
constexpr errc to_errc(error why) noexcept {
  switch (why) {
  case error::not_there:
    return errc::not_found;
  case error::already_there:
    return errc::exists;
  case error::others_can_use:
  case error::given_to_others:
  case error::somebody_elses:
  case error::folder_is_open:
    return errc::authentication; // nobody can say whose secret it is by now
  case error::empty:
  case error::too_long:
    return errc::malformed;
  case error::no_rights_here:
  case error::no_place:
  case error::cannot_lock:
  case error::would_show:
    return errc::unsupported;
  case error::disk_full:
    return errc::no_space;
  case error::nothing_to_keep:
  case error::name_too_long:
  case error::answer_too_long:
  case error::not_text:
  case error::several_lines:
  case error::not_the_same:
    return errc::invalid_argument;
  case error::cannot_read:
  case error::cannot_write:
  case error::perhaps_lost:
  case error::no_answer:
    break;
  }
  return errc::io_failure;
}

} // namespace vtr::secrets
