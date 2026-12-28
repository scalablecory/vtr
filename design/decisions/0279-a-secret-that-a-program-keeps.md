# 0279: A secret that a program keeps

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-28)
- Date: 2026-12-28
- Phase: 12m
- Governs: `libraries/security/secrets/`, `hal/linux/secrets-linux/`,
  `hal/windows/secrets-windows/`, `libraries/security/crypto/`, `cmake/vtr.cmake`

## Context

`crypto::box` (decision 0242) locks a file with a key, and leaves the key to the program.
Two of our own examples, a backup and a device with a certificate, needed sixty lines each
to keep one, and each was wrong once: a key that everybody could read for a moment, and
half a key after a full disk. `net-linux` and `net-windows` have the same steps again, for
a web server. And whoever wanted a file opened by a passphrase was sent to another
library.

It is for somebody who writes a small program with something to hide and is no
cryptographer. The wishes are Claude's, from the examples; the PC lead chose among them.

## Alternatives

- **The calls in `crypto`.** It is portable and names no system; images link it.
- **The calls in `network`,** where they are today. A backup program has no network.
- **The key in the system's store** (Credential Manager, DPAPI, the Secret Service). Three
  things with three behaviours, none on a server without a desktop. Listed as not there.
- **Warn, and go on with a key that others can read,** as the web server does. A person
  looks at a server's log. A backup runs at night, and nobody reads what it says.
- **Close the file to others, and go on.** The secret may be known already, and the
  program would hide that. The one who can judge it is a person.
- **scrypt or PBKDF2.** Both have an RFC. PBKDF2 needs no memory, so a graphics card tries
  words at a great rate; RFC 9106 has the newer answer, with a recommended choice of its
  own.
- **A passphrase box without a check of its key,** which is 32 bytes shorter. Then a file
  can be built that opens under two passphrases, with two contents: the reader of the
  first version built one, for "password1" and "letmein".
- **`lock(name, content)`,** as decision 0242 had it. Both are text. Written the wrong way
  round it compiles, encrypts the name, and the content is nowhere: a person's only copy.
- **A default cost.** Nobody can guess how long a person waits, or on what machine.

## Decision

- **1. `secrets` is a portable library with the promises and the steps,** over the few
  calls that a system has for files and for a terminal. `secrets-linux` and
  `secrets-windows` bring them, and a program names `secrets-system`, as with `random`
  (decision 0242 item 8). The steps are tested over a disk that fails at each of them.
- **2. A secret is made under a drawn name, for its user alone, and gets its own name when
  it is whole and on the disk.** The name never takes the place of another file, so two
  programs that start at once end with one secret. The folder goes to the disk before the
  call returns: a program may lock its only backup with the key at once. So it does when a
  secret is only read, as another program may have made it a moment ago. When the system
  cannot promise that, the program is told (`perhaps_lost`). What an ended program left
  under a drawn name is removed by a later call, once it is a minute old.
- **3. The rights are looked at on an empty file, before the secret is drawn.** A stick
  with FAT is refused with no secret made. That file is removed again before a person is
  asked, who may end the program there.
- **4. A secret that others can read, change or exchange stops the program.** So does one
  that is another user's, or in a folder where others may take it away. The folders above
  are not looked at, and the README says so. The administrator is no other, as that one
  can read everything. A message has a command only where one thing is right in every such
  case, and names `secrets::read`, which only tells, where it may be meant so, as in a
  container. The price: a backup that was restored with ordinary rights does not work
  until somebody acts. Where the system does not say who can read a file, the program goes
  on.
- **4a. `with_group` says that the group of the folder is meant to have the secret,** as
  in a container's volume, which belongs to a group and lets it write. It is said at the
  call, never guessed, and everybody else is refused as before.
- **4b. A link is followed, and each folder on its way is looked at like the last.** The
  administrator does not follow a link that another user may have made: with `sudo` a
  stranger's link would choose which file is read, or written over. A link that the system
  cannot follow is a refusal and never "no file", from which a second secret would come.
- **5. What is there is never written over but by `replace`,** an empty file included.
- **6. A passphrase is asked for without showing it, or not at all.** What is too long,
  has several lines or is no text is refused, never cut. A new one is asked twice.
- **6a. The likeliest loss is a second secret somewhere else,** made without a word
  because the program was started in another folder. So `path_for` gives one place for
  each user and program, and `read_or_make` can say that it made something new.
- **6b. `lock` answers "another has it" and nothing else that way;** every other reason is
  thrown. On Windows it is a file of ours that stays, since one that goes away with the
  lock could be a user's own, or be gone while the next program opens it.
- **7. BLAKE2b (RFC 7693) and Argon2id (RFC 9106) join decision 0045's set.** Argon2id
  takes its memory from the caller, says how much it needs, and computes its lanes one
  after the other. Its first half does not depend on the passphrase in where it reads; the
  second half does, as the RFC has it.
- **8. A cost is always named by the caller.** Three have names that say who waits
  (`small_machine`, `half_a_second`, `few_seconds`). `passphrase_box::make` refuses one
  below the least on OWASP's list for passwords, because `{64, 3}`, meant as MiB, is 64
  KiB; `weak_cost` is the way past it, for tests and tiny machines. The type is written in
  the call: braces alone do not compile, as one pair more would have made a `weak_cost`.
- **9. `passphrase_box` keeps in the file all that it takes to open it but the words:**
  the cost, the salt, a check and a `box`. Its header changes the key and the check, so a
  changed one does not open.
- **10. The check** is 32 further bytes of Argon2id's result, compared in constant time
  before the box is opened. A file opens under one passphrase, and "wrong passphrase" can
  be told from "damaged". It tells somebody who tries words nothing new: the box's tag
  says the same for the same price.
- **11. A stranger's file cannot take what it likes.** `open` reads the cost first, and
  refuses more than `most` before it takes memory. The default is `few_seconds` in up to
  64 lanes, and the refusal says what the file asked for. A lane counts in the work as 32
  KiB.
- **12. `lock` takes its two texts by name:** `lock({.name = ..., .content = ...})`, for
  `box` too. Without the names it does not compile, nor with a `to_lock` that was kept,
  whose bytes may be gone. This replaces the form in decision 0242.

### Not now

- A stored form of a user's password, with its check at a login. `argon2id` alone is no
  such thing, and the guide says so.
- A box in pieces, for a file larger than memory (decision 0242, "Not now").
- `net-windows` still answers "no" to whether others can read a file, without looking.
  `secrets-windows` looks. Passing its answer on would change what the web server prints.

## Consequences

The examples lose their lines, and a wrong step in them can no longer be copied. A program
stops more often than before, each time with what to do. A file locked with a passphrase
is ours in its format: another library can open it with Argon2id and ChaCha20-Poly1305
from the description in the header, and no tool does it today.

We revisit item 4 when people meet the refusal and mend it by making the program worse,
and item 8's names when computers have become faster by a factor of four.

## Evidence

RFC 7693's and RFC 9106's vectors, and by the reader of 258c2d5bc a model of its own from
the RFCs: 340 cases of Argon2id and 1,221 of BLAKE2b agree, and five large ones with the
reference implementation. The costs were measured roughly on one desktop (AMD Ryzen 9
5950X, with other work on it): 0.03 s, 0.6 to 0.9 s, and 3 to 4 s.
