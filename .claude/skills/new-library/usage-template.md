# Usage guide template

`USAGE.md`, beside the component's README. The README is the reference; the guide is the
pitch and the path. Its reader has a program to write and has not decided to use this
library. By the end of the first screen they should want to, and by the end of the page
they should know how.

## What makes one good

- **Open with the reader's problem, not with the library.** "A log file full of
  `2026-12-23T14:03:09Z` has to be sorted by time", not "charconv provides functions for".
- **The first program does something a person would show a colleague,** in as few lines as
  the API allows, and its output is worth looking at. Not `assert(f(1) == 1)`.
- **Each task is one a program really has,** titled as the reader would say it ("Take the
  limit from a config file"), not as the API is laid out ("The `options` struct"). Say
  what changes from the program before; do not repeat the rest.
- **Go from the common case to the flexible one:** a limit, an allocator, a backend of
  your own, the simulator, no OS. Take the ones that this component's users meet, and
  stop: at most three tasks after the first program, unless the component is large.
- **Say it once, plainly.** Short sentences, no superlatives, no history, no decision
  numbers. Name a limit or a cost where the reader meets it, and link the README for the
  rest.
- **Promise only what is shown.** For each "never", "every", "nearest" or "the same
  everywhere", find the line of the header or the test that proves it for a reader's own
  program (their compiler flags, their loop), or cut it. A title that promises a property
  is over an output that prints the property. A sequence of calls is in a tested example
  or is not in the guide.
- **Show the cost.** A guide of a coroutine, protocol or allocator library says where it
  allocates, how large its coroutine frames are and how an error comes back, where the
  reader meets each, with numbers that a test holds. A measured time names its machine.
- **Show a picture of what one looks at:** an SVG that an example writes. Give it a
  background of its own, and look at it on a light page and on a dark one.
- **Don't soften the code.** When the obvious line does not work, the example shows the
  line that does, and "Where it stands" names the friction.

## Code

Every code block is the text of an example that a test runs. A line above the fence says
which, and `tools/usage/usage.py sync NAME` writes the text, so leave a new block empty:

| Marker | The block holds |
|---|---|
| `<!-- example: examples/first.cpp -->` | the whole file |
| `<!-- example: examples/first.cpp#limits -->` | the lines between `// guide: limits` and `// guide: end` in that file |
| `<!-- example: ../../../platforms/x/demo/boot.cpp#image -->` | an image's program that calls its platform, where a library's example cannot; the guide also has an `expected:` block of a test of `x` |
| `<!-- output: examples/first.out -->` | what the program prints, whole |
| `<!-- expected: ../../../platforms/x/CMakeLists.txt#boot_qemu -->` | lines that the test `boot_qemu` of that CMake file expects of its image (`sync` leaves it to you) |

A picture has no marker: `![What it shows](examples/first.svg)`, where the `.svg` is the
`OUTPUT` of the example that prints it.

- The first program is shown whole, so that nothing a newcomer needs is out of sight.
  Later ones show the part that is new. A name in it that the reader has not met is shown
  or said: what a short namespace name stands for, the header a new type comes from, how
  the object it is called on was made and its result unwrapped, every value of an
  enumeration that the obvious variation needs.
- Say how objects share what they share (three sensors on one bus).
- Shell commands and CMake calls are said in the text (`vtr::<name>`), not in a block.
- One example for each task, `examples/<name>_<task>.cpp`. It opens with a line saying
  what it does, handles its errors as a real program would, and prints to standard output.
- A loop over a device, a stream or a file has a bound, and the example runs it against
  each fault that could keep it going, so the output shows how it ends.

An example is registered in the component's `CMakeLists.txt` with its expected output,
which the test `<example>_runs` compares line for line:

```cmake
vtr_example(NAME <name>_first SOURCES examples/first.cpp DEPS <name>
  OUTPUT examples/first.out)
```

- `tools/usage/run_example.py --write <component>/examples/first.out --
  build/linux-gcc/vtr/<name>/<example>` writes the file from a run, once `check.py build`
  has built the example. Read it: from then on it is the claim.
- `...` stands for any text in a line, and alone on a line for any lines: for a time, an
  address or a measured rate only. Give a program fixed seeds and a simulated clock before
  you reach for it.
- A program that serves or waits takes `DRIVER examples/<name>_client.py`: the script
  starts the program (its command is the script's arguments), talks to it and stops it,
  and what the script prints is the output.
- A program that refuses its input takes `STATUS <n>`, the exit status it then has.
- An example that reads what another writes: both tests run in one directory; join them
  with ctest's `FIXTURES_SETUP` and `FIXTURES_REQUIRED` (`libraries/media/wav/`).
- A driver for a device runs on its register model, as its tests do. Beside that bench,
  the guide shows the board's side: `vtr_example(NAME <name>_board ... BOARD arm)`
  compiles it for a no-OS preset of that processor and never runs it, and the guide says
  so (`hal/pico2/examples/pico2_crossing_board.cpp`). Where QEMU has the device, better: a
  test in `platforms/` links the file into an image and boots it (`kernel_guides_demo`),
  and its lines, in an `expected:` block, are the example's output.
- The example that carries the footprint gate keeps its `FOOTPRINT <name>`.

## The skeleton

The four headings below are fixed, in this order; the tasks between the first two are
yours. Replace every `<...>`.

````markdown
# <name>: <what it is for, in under ten words>

<One paragraph: the problem, as the reader meets it, and what this library makes of it.
The last sentence names what the reader has today without it, and when that is enough.>

## A first program

<A sentence on what it does.>

<!-- example: examples/<name>_first.cpp -->
```cpp
```

<!-- output: examples/<name>_first.out -->
```text
```

<What to notice: at most three sentences. What to link: `vtr::<name>`.>

[In your own program](<../..>/USAGE.md#in-your-own-program): how CMake gets this library.

## <A task, in the reader's words>

<What the program needs now, and the line that gives it.>

<!-- example: examples/<name>_<task>.cpp#<part> -->
```cpp
```

<What it printed or returned, and what it costs or limits.>

## When it goes wrong

<The failures a user meets, by what they see: the kind thrown or the value returned, its
message, and what to do. Show one being handled. For a component that cannot fail, say so
in a sentence, and what stays the caller's to get right.>

## Testing your program

<How a program that uses this is tested without the device, network or clock: the
simulated backend, the model, the seeded source, with the line that swaps it in.>

## Where it stands

Grade: **<shippable | informed demo>**, by [five points](<../..>/plan/phase-12l-usage.md#the-rubric).

<Two or three sentences a user can act on: what it is ready for, what is missing.>

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `<the line of an example that shows it>` breaks <1 to 5>: <why, in the reader's terms>.
  Wanted: <the line you would rather write>.
- "<the README's words for what is missing>" breaks <1 to 5>: <what it costs the reader>.
  Wanted: <what you would rather have>.
- Held by the release check: `<the item in ratchet.json>`.
````

The line "In your own program" ends the first section; `usage.py sync` writes it, link
included. The rubric and its five points are in `plan/phase-12l-usage.md` ("The rubric").
A friction is a list item that starts with the code, as it stands in the example, and
`breaks` with the point's number: the check looks the line up, so the item goes when the
line does. A gap that no line of an example shows starts with the README's words for it,
in quotes, and counts the same. A shippable component lists neither. The "Held" item is
only for a component with a `config-valid` or `test-files` entry in
`tools/check-release/ratchet.json`, one for each.

## The short form

For a component in the "Short form" list of `plan/phase-12l-usage.md`, which a program
links and does not call, or which only an image can run. These three sections and no
other:

````markdown
# <name>: <what works once it is linked, in under ten words>

<Who should reach for it, and who has it already without asking.>

## What you get

<What linking `vtr::<name>` changes, what it costs in bytes, and what it leaves to you.>

[In your own program](<../..>/USAGE.md#in-your-own-program): how CMake gets this library.

## What then works

<A program or an image that shows it.>

<!-- expected: ../../../platforms/<board>/CMakeLists.txt#<test> -->
```text
<lines which that test expects, copied from its call>
```

## Where it stands

<As above.>
````

Its evidence is an image's test, as here, or an example with its output, or both. If
nobody calls it, say so; do not make up a program that would.
