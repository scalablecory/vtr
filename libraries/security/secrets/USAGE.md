# secrets: a key or a password that your program keeps for itself

A program with something to hide needs a place for its key. It is easy to write such a
file and hard to write it right: others can read it for a moment, a full disk leaves half
of it, and two starts at once make two keys. `secrets` does it in one call.

## A first program

The thermometer in your greenhouse sends its readings over a network that others use too.
It signs each one, so that nobody else can send one in its name. For that it needs a key
that nobody can guess, the same one tomorrow, in a place where the other people on this
computer do not find it. With `secrets` that is one call.

<!-- example: examples/secrets_key.cpp -->
```cpp
// The thermometer in the greenhouse signs what it says, so that nobody else can say it in its
// name: `secrets_key 21.5` prints a signed reading, and `secrets_key` alone the public key, which
// whoever reads them needs.
#include <print>
#include <string>
#include <string_view>
#include <vtr/core/output.hpp>
#include <vtr/crypto/ed25519.hpp>
#include <vtr/crypto/hex.hpp>
#include <vtr/random/system.hpp>
#include <vtr/secrets/system.hpp>

using namespace vtr;
using crypto::ed25519;

int main(int argc, char** argv) {
  std::string file = "greenhouse.key";
  try {
    file = secrets::path_for("greenhouse", "greenhouse.key"); // the same place from every folder
    if (argc == 2) {
      random::system_source chance;
      const ed25519::signer me(secrets::read_or_make_key<ed25519::key>(
          file, chance, [&] { std::println("I made a new key. It is kept in {}", file); }));
      std::println("{} {}", argv[1], crypto::hex(me.sign(std::string_view(argv[1]))).view());
    } else {
      const ed25519::signer me(secrets::read_key<ed25519::key>(file)); // never makes one
      std::println("my public key is {}", crypto::hex(me.public_key()).view());
    }
    return end_of_output();    // whether all of it was written
  } catch (const failure& e) { // there is none, others can read it, the disk is full, ...
    std::println("{}: {}", file, e.what());
    return 1;
  }
}
```

The first reading draws the key. Each one after that reads it back:

<!-- output: examples/secrets_key.out -->
```text
$ secrets_key
~/.local/share/greenhouse/greenhouse.key: the file with the secret is not there
$ secrets_key 21.5
I made a new key. It is kept in ~/.local/share/greenhouse/greenhouse.key
21.5 5f0c81d7a94e...
# the next day, from another folder
$ secrets_key 21.5
21.5 5f0c81d7a94e...
$ secrets_key
my public key is 5f0c81d7a94e...
# somebody empties the file
$ secrets_key 21.5
~/.local/share/greenhouse/greenhouse.key: the file with the secret is empty: take the copy, or remove the file if nothing was ever made with it
```

`read_or_make_key` makes the key once, and `read_key` never does: a new key would be
nobody's, and could open nothing that an old one locked. So the call that only asks for
the public key says that there is none yet. (Whoever hears a reading can send the same one
again: put the time into yours.)

Link `vtr::secrets-system` and include `<vtr/secrets/system.hpp>`. The same program runs
on Linux and on Windows. What it does not leave to you:

- **It is found again.** `path_for` gives the folder where this user's programs keep their
  things. `"greenhouse.key"` alone would be a file in whatever folder you start the
  program from, with another key in each. So the program also says when it made a new one.
- **The file is yours alone from its first moment.** It is not made and then closed to
  others: somebody could look in between. On a disk that knows no rights, such as most USB
  sticks, no file is made, and the program is told.
- **It is whole or it is not there,** also when the power fails while it is written, or
  the disk is full. Two programs that start at one moment both get the same key.
- **What is there is never written over.** An empty file may be all that is left of a key
  that opens your backups. The program stops and says so.
- **A file that others can read is refused.** The message says how to close it. Somebody
  may have the secret already: think about a new one.

`crypto::box::key` and the other keys of [`crypto`](../crypto/USAGE.md) are kept the same
way. For most programs these two calls and `path_for` are all that they need of `secrets`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Things to do with it

### Keep a secret that is no key

The code that opens the garage from a phone has twelve digits, because somebody types it.
`read_or_make` keeps any bytes. You give it a function that makes them, and it calls that
only when there is no file yet:

<!-- example: examples/secrets_first.cpp#code -->
```cpp
secrets::bytes new_code() {
  auto luck = random::generator::from(random::system_source{});
  secrets::bytes code(12);
  for (std::byte& one : code)
    one = static_cast<std::byte>('0' + luck.below(10));
  return code;
}

int main() {
  std::string file = "garage.code";
  try {
    file = secrets::path_for("garage", "garage.code"); // the same place from every folder
    const auto code = secrets::read_or_make(
        file, new_code, [&] { std::println("I made a new code. It is kept in {}", file); });
    std::println("Type this into the app on your phone: {}", code.text());
  } catch (const failure& e) { // others can read it, the disk is full, ...
    std::println("{}: {}", file, e.what());
    return 1;
  }
}
```

<!-- output: examples/secrets_first.out -->
```text
$ secrets_first
I made a new code. It is kept in ~/.local/share/garage/garage.code
Type this into the app on your phone: 482910375566
# the next day
$ secrets_first
Type this into the app on your phone: 482910375566
# somebody empties the file
$ secrets_first
~/.local/share/garage/garage.code: the file with the secret is empty: take the copy, or remove the file if nothing was ever made with it
```

### Ask for it, instead of drawing it

The function that you give may ask a person:

<!-- example: examples/secrets_token.cpp#ask -->
```cpp
// Typed or pasted once, by a person or a script, and read back in each run after that.
secrets::bytes token(std::string_view file) {
  return secrets::read_or_make(
      file, [] { return secrets::ask_passphrase("The token from your weather account: "); });
}
```

What is typed is not shown. A script gives the same on the standard input, one line.
Ctrl-C ends the program as always, and the terminal shows again.

For a passphrase that a person makes up, call `secrets::ask_new_passphrase`: it asks
twice, as nobody sees a slip of the finger. Do not keep such a passphrase in a file.
`crypto::passphrase_box` locks a file with it, and then nothing has to be kept.

### Put another one in its place

<!-- example: examples/secrets_token.cpp#change -->
```cpp
void change_token(std::string_view file) {
  const auto mine = secrets::lock(file); // one at a time, until this returns
  if (!mine) {
    std::println("another window is changing it");
    return;
  }
  const auto fresh = secrets::ask_passphrase("The new token: ");
  if (fresh.empty())
    std::println("nothing was typed, so the old one stays");
  else
    secrets::replace(file, fresh);
}
```

`replace` gives whoever reads at that moment the old token or the new one, never a half.
`lock` holds until `mine` goes. It keeps out programs that ask for it too, and no others.
It is one for all files of a folder.

<!-- output: examples/secrets_token.out -->
```text
$ secrets_token
~/.local/share/weather/weather.token: nothing was typed or given where the program asked for it
$ echo '' | secrets_token
~/.local/share/weather/weather.token: the secret is empty, so there is nothing to keep, and no file was made
$ echo 'k7-Regen-in-Oslo' | secrets_token
asking for the weather with a token of 16 letters
$ secrets_token
asking for the weather with a token of 16 letters
$ echo 'q2-Sonne' | secrets_token new
asking for the weather with a token of 8 letters
$ echo '' | secrets_token new
nothing was typed, so the old one stays
asking for the weather with a token of 8 letters
```

### Read one that somebody else put there

A container's volume often belongs to a group that the program is in, and the program is
to make its secret there. Say that the group may have it:
`secrets::read_or_make(path, draw, secrets::with_group)`, and the same word at the end of
`read_or_make_key` and `read_key`. Everybody else is refused as before, and a new file is
still for its user alone. On Windows the word changes nothing.

Where everybody may read the file, and that is meant so, ask for it as it is, and decide
yourself: `secrets::read(path)` gives nothing when there is no file. Otherwise it gives
`content`, and in `others_can_read` and `others_can_write` whether others can:
`known::yes`, `known::no`, or `known::not_known` where the system does not say. When one
is `yes`, `because` is the reason, one of the errors below: `folder_is_open` when only the
folder is the matter. A key type takes the bytes:
`crypto::box::key::from_bytes(found->content)`.

## When it goes wrong

Each of these throws a `vtr::failure` whose `what()` is a sentence for the person at the
computer. It does not name the file: a `failure` of `vtr` holds no text of yours. Give the
path a name before the `try`, and print it in front, as the programs above do.

| What you see | Why | What to do |
|---|---|---|
| "others on this computer can read or change the file" | it was copied or restored with ordinary rights | `chmod 600 FILE`; on Windows `icacls FILE /reset`, then `icacls FILE /inheritance:r /grant:r YOU:F` |
| the same, and "it looks as if somebody gave them that right" | it is the administrator's, or a group's, as for a service | if it is meant so, say `secrets::with_group`, or take the file with `secrets::read` |
| "belongs to another user of this computer" | the program ran as somebody else before, or with `sudo` | start it as the same user each time |
| "others can write in the folder of the secret" | they could put a file of theirs in its place; with `sudo` also when another user's link leads to it | move it to a folder that is yours alone, or give the path without the link; for a container's volume say `secrets::with_group` |
| "the file with the secret is empty" | a copy that failed | take the copy that you put away |
| "this disk does not keep a file for one user alone" | a USB stick or a camera's card with FAT | keep it on another disk |
| "the file cannot be read" | another user's, a folder, a link to nothing, or on Windows a link that Linux made | look at it; give the path that the link leads to |
| "the system does not say where this user's programs keep their files" | a service has no home | give a whole path yourself |
| "two programs cannot take turns with the file here" | the folder is not there, or a network drive knows no locks | make the folder, or keep the file on another disk |
| "this terminal would show the passphrase" | the program cannot switch that off here | give it through a pipe |
| "several lines were pasted" | the first line alone could be wrong without a word | paste one line |

A restored backup is the usual surprise: many tools give a file ordinary rights again, and
then the program stops until somebody closes it.

## Testing your program

Give it a folder of its own (`XDG_DATA_HOME`, on Windows `LOCALAPPDATA`, is where
`path_for` looks), start it twice, and look at the file. Do not test with a key that you
use. The test of the first program above does that, from two folders, and then empties the
file (`examples/secrets_key.py`).

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It says no where a program would otherwise go on with a secret that is lost or known. What
it cannot see, it does not promise:

- It looks at the file and its folder, not at the folders above. Whoever may write in one
  of those can put another folder in its place. The administrator can read everything.
- The secret is erased from the program's memory when it goes. A copy that you make is
  not, nor what the system writes to its swap file, or to a file when the program crashes.
- What is pasted over several lines is refused when the rest comes within 0.05 s. What
  comes later goes to whoever reads next.
- The rights that a Windows service or a network drive give are read as Windows says them.
  This was not tried with every kind of drive.

What a program would want besides:

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "The stores that systems have for passwords" breaks 4: the secret lies in a file, not in
  what Windows or a Linux desktop has for passwords.
