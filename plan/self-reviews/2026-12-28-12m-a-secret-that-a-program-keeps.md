# Self-review: a secret that a program keeps

- **Date:** 2026-12-28. **Plan items:** phase 12m, `crypto` and `uri`; decision 0279.
- **Branch:** `worktree-agent-a50c23fe686eaf710`, reported and merged at 308bf9d95.
- **The lead's notes:** merged without conflicts; the branch's N-new is N169 now. The
  checks after the merge were still to run when this was written.

## The lead's three questions

**1. Why did the readers find what they did?** First a correction: not all of it was
use. Some findings were faults in the code: a secret was given out before its folder was
on the disk, two threads that asked left a terminal without echo, `lock` deleted a user's
own `NAME.lock`, a volume's group was refused, and root followed a stranger's link. But
the four that the lead names were none, and they are the likeliest ways to lose a file.

| What was found | What I had checked | What nobody had asked |
|---|---|---|
| Started in another folder, the program makes a second key | two starts at once, in one folder | what is different at the next start? |
| `{64, 3}` meant as MiB locks with 64 KiB | the bounds that RFC 9106 gives | what does a person think that this number is? |
| `lock(content, name)` compiles, and the content is nowhere | that a wrong name does not open | what if two arguments of one type are swapped? |
| A message's `chmod` does not help | that the message comes | has anybody done what it says, and started again? |

They have one cause. **I tested what I promised, over states that I had listed, and I
wrote each call as I had meant it.** My table for item 1 had the states of a file: half,
empty, somebody else's. It had no column for the person: where they stand, what they
typed, what they do next. A mutant cannot find that either. It changes a line that is
there, and all my tests called `lock` with the arguments in the right order.

Three details made it worse:

- **The test shared the program's blind spot.** The driver of `crypto_backup` started
  everything in one folder, because the old example did. With another `cwd` for the second
  run it shows the loss of a key in one line. `x509_device`'s driver does that now.
  `crypto_backup`'s, which was the case found, still does not: I saw it while writing
  this.
- **A right answer hid a wrong one.** `lock(name, content)` came from decision 0242, had
  been through a review, and was on main. I copied its shape for `passphrase_box`,
  because consistency looked like quality.
- **A mend was text to me, and not behaviour.** I tested that the sentence appears. The
  reader ran the command in it: `chmod` on a disk that knows no rights changes nothing,
  and for a file that a group was given on purpose it stops the other program.

**2. What should a design for somebody who is no expert ask before the first line?** This
is the page that I would send with the design, answered for each public call:

1. **Write the call wrongly in ten ways,** and note for each whether it compiles, and what
   is lost if it does: arguments swapped, a unit mistaken, an answer dropped, braces added
   until it compiles, a temporary kept, an empty text. If something is lost without a
   word, the shape of the call changes, not its comment.
2. **What is not the same at the next start?** The folder, the user (`sudo`, a service,
   cron), the machine, the clock, a restored backup, a second copy of the program. What
   does the program then find, and what does it make anew in silence?
3. **What does the person lose for good, and when are they told?** Here it is the key. So
   a new key must be announced with its place, in the first program of the guide.
4. **For each message: who reads it, what will they type, and is that right in every case
   that gives this message?** If not in every case, the message says what was seen and
   gives no command. Each mend is run by a test, and then the program again.
5. **Which numbers must they choose, and could they know them?** If not, a named choice
   that says what it costs in their words.
6. **Whose ordinary set-up does a refusal hit?** Docker's 0444, Kubernetes' group, a
   OneDrive folder, a stick with FAT. A refusal is safe for us and a dead end for them.
7. **What do they believe afterwards that is not so?** "Wrong passphrase" for a file that
   was cut is an example.

Questions 1, 2 and 4 would have found all four. They need no code, only the calls written
down, so they fit into the page that the lead asks for before building. I sent that page,
and it had the file's states, the format and what is untrusted. Nobody asked for the rest,
neither the brief nor I.

**3. What does net-linux's leak say about our checks?** `system_network.hpp` included a
header of `secrets` for one member. With that, every program with `using namespace vtr;`
got a new name, `secrets`, and `web_client_redirect_test.cpp`, which has an array of that
name, did not compile. net-linux's own tests, both compilers, and its release and lint
steps were green. `check.py test --dependents net-linux` found it.

- **A gate asks whether a component is well, not whether its users still build.** The
  outer tier leaves dependents out on purpose, and that is a fair price for behaviour. For
  a changed public header the cheap half is missing: compile the users, run nothing.
- **It was luck that a test of ours used the word.** 820 `.cpp` files of the tree have
  `using namespace vtr;`, 143 of them examples, so we show users to write it. For them,
  each namespace that a header brings in is a part of its interface. Nothing counts it.
- **A check that needs no luck** compares what a public header brings before and after:
  the set of `vtr` headers that it reaches, or the names directly in `vtr`. A new one is
  told, as a grown size is, and a sentence in the CHANGELOG accepts it. `sweep.py
  --alone` compiles these headers already, so the list of includes is nearly free.
- **It is also a cost in time.** The same include made each network program read the
  headers of `secrets`. "New code for a few users goes in a header of its own" was in my
  instructions, and I read it as a rule about code, not about an include for one member.

## Process

- **The order was right where I followed it:** the design page first, uri and BLAKE2b
  while it was read, the readers before the mutants. Two readers saw crypto twice and
  `secrets` twice, and each look changed the interface. Mutants before them would have
  been run on code that went.
- **The examples should have come right after `secrets`, not at the end.** They were its
  first users. Written when `secrets` was new, they would have shown that a program needs
  `path_for`, that it wants to say when a key was made, and that a refusal does not name
  its file. I learned the first two from the reader; the third is still open.

## Inefficiency

- **22 of 23 Windows entries did not run,** after their compile step, since
  `secrets_windows_test` has one case that skips here, and a skip anywhere in the program
  stops every entry without a `filter`. The answer is a filter for each. I had met the
  same rule at the gate and did not think of it.
- **Two closing gates of 12 min 22 s and 13 min 07 s.** The first found that 41 crypto
  entries had no verdict and that `careless` had two complaints. An early `gate secrets
  --only careless` takes seconds. The early gate that I ran was `--only release,lint`, as
  the worker's file says.
- **Why those 41 entries "never ran" I have not explained.** They had been run from a list
  in the scratchpad and were committed as killed. The entries of `secrets`, run in the
  same way, were accepted as proven.

## Rework

- **Eight Linux entries survived.** Six were about groups, access lists and other users,
  which this machine cannot show with real files. The program with injected calls existed
  and had no such call. I had listed the calls that can fail, not those that answer
  something about people.
- **That program did not see every `open` on linux-gcc.** An optimizing GCC calls
  `__open_2`. Faults injected into `open` did not happen there, and the cases passed. A
  new case that needed the call to be seen showed it, by failing on one compiler only.
- **`with_group` as a parameter's name** hid the new constant of that name; Clang refused
  it, GCC did not.

## The work product

- **`secrets` has the right cut:** the steps are portable and tested over a disk that
  fails at each call, and the systems are thin. `file_steps` and its table are what the
  next system would start from.
- **`calls.hpp` has many ways in:** `read`, `read_key`, `read_or_make`,
  `read_or_make_key`, `make`, `replace`, `lock`, with `if_possible` and `with_group`. Each
  has a user, but a beginner meets nine names. I would look at whether `read_key` and
  `read_or_make_key` suffice for the first page of the guide, with the rest behind it.
- **A failure should carry the name of its file.** Both examples now have a variable `at`
  or `file` only for their `catch`. That is worth doing soon, in `secrets` first.
- **`net-windows` answers "no" without looking,** beside a library that looks. That is an
  open sub-item, and the one that I would take first: a wrong "no" is worse than none.

## Scripts and tools

- **`mutate.py`, when an oracle skips:** name the case that skips and propose a `filter`,
  before the mutants are compiled. It would have saved the first Windows run.
- **`check.py gate NAME --users-build`,** or a step of it when a public header of NAME
  changed: the users are compiled on linux-gcc and nothing is run.
- **The headers that a public header reaches,** before and after, as described above.
- **A small script of mine ran one test on several presets side by side** and printed each
  result. I used it five times. `check.py test NAME -p a,b,c` runs them in turn.

## Instructions

- "`check.py gate NAME --only standalone,lint` first, after a component's first code
  commit": for a component with examples, `careless` belongs there too.
- The worker's file has questions for a wire, a device, a file and a promise about what a
  person sees. It has none for a person who **writes** the call. That is the page above.
- "Write the questions for the reader before the code and answer each with a test
  yourself" is right, and I did it for the states of the file. A person who writes a list
  of their own blind spots gets a short list; the seven questions are a start for it.

## Recommendations

1. **Agent or skill (`new-library`):** the seven questions, as a part of the design page
   for each library whose user is no expert. Question 1 with the ten wrong calls in it.
2. **Rule (tests), and code:** a mend that a message names is run by a test, and then the
   program again. A driver of an example starts it from two folders. Both are still
   missing here: `secrets_first.py` looks for the words `chmod 600` and does not run them,
   no test runs the `icacls` line, and `crypto_backup.py` stays in one folder.
3. **Script:** a changed public header of a component compiles its users in the gate.
4. **Script:** the names or headers that a public header newly brings are told.
5. **Script:** `mutate.py` names the skipping case and proposes a filter.
6. **Rule (tests):** a test that takes over the C library's calls first shows, on each
   compiler, that each of them is reached.
7. **Agent:** `careless` in the early gate of a component with examples.
8. **Code:** `secrets`' failures carry the file's name; `net-windows` looks at the rights.
9. **Prompt:** a brief that replaces code in examples puts the examples second, before the
   library's reader.
