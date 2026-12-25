# Self-review: the theme studio, themes beyond sRGB

## 1. Header

- Date: 2026-12-25. Plan item: 12o, themes of Display P3 and Rec. 2020 in `theme`, their
  style sheet, and the studio that picks, shows and exports them (decision 0239).
- Branch `worktree-agent-a7c9aeea9e7e4635e`, tip 65e7e91d3, merged by the lead as
  22bd0a777. Only `PLAN.md` was in conflict; no fixes by the lead.

## 2. Process

- **The promise was checked in the wrong form.** A wide theme held 4.5 to 1 in full
  precision, and I called it done. A screen shows bytes. The lead asked for the bytes of
  sRGB, and 2,082 of 6,000 P3 palettes were short there. The first sweep of a promise
  about what a person sees belongs on the last form that the program gives out.
- **Mutations came last, days of work after the code.** Of 18 new studio entries four
  survived. One showed dead code (a clamp in `screens.cpp`), one a missing case (the exact
  color fails on P3 alone), one a missing line in a list of refused links. Each would have
  been a minute's work beside its feature.
- What worked: a list of every color before and after, compared by a script. It showed at
  once that asking for the bytes of P3 as well moved three times as many colors, and it
  settled that choice without a debate.

## 3. Inefficiency

- The first gate took 12 minutes and failed on a name that hides a role, which Clang
  refuses and GCC does not. The case was one or two batches old. I had built the studio's
  tests on linux-gcc alone; `precheck` compiles no test.
- The gate for `theme-studio` then ran again whole, 3 minutes 20 s for one renamed
  variable, 101 s of it `deps`.
- 30 minutes of mutation runs were for entries whose lines had only moved. 39 of 40 were
  killed as before; the other one was worth knowing (below).

## 4. Rework

- **The first fix for the bytes asked for P3's too**, and moved 3,882 colors by 0.005 or
  more. Taken back for sRGB's alone.
- **Black text on the color, white on its bytes.** The check asked whether some text is
  readable on each, not whether the same one is. The sweep found it as 8 and 31 findings.
- **A test with the wrong coordinates.** I gave `theme::tone` a and b; it holds chroma and
  hue. I had not opened the header again. The mutant that it was meant for was no fault at
  all, since the bisection after it repairs what it broke.
- **An entry that survives now.** Deducing the type of `checked::colors` from a checked
  call made the line for the dark mode a second guard. Nothing but the rerun would have
  told me.
- **A number in 0239 (4,510) was from a run before the last change**; the README had the
  right one (4,514). Seen only when I read both for the report.

## 5. The work product

- `theme`'s contrast rule is in one place now (`has_contrast` in `hex.hpp`), and a type of
  color says itself what a screen makes of it (`rounded_by_screens`). That shape is right.
- `derivation::partner()` reads the narrower theme's partner. A theme that depends on the
  narrower one for more than that should get it as an argument with a name, not by a
  pointer that may be null. Not worth a change for one use.
- `studio/notes.cpp` derives and checks whole themes for each way out. It is fast enough,
  and the first thing to look at if notes ever feel slow.
- The hardest theme takes 17 s of Clang. A user meets that as a slow build with no reason
  given; `USAGE.md` could say what makes a recipe dear.

## 6. Scripts and tools

- `build/scratch/wide/bytes.sh` built a sweep against the headers before and after a
  change, and `moved.py` compared them; I ran them about ten times. A tool for it:
  `sweep.py PROGRAM.cpp --base REV`, output the count of lines that differ, the largest
  differences and the time. It would serve every library whose output is numbers.
- To probe while `mutate.py` holds the tree I unpacked `git archive HEAD` by hand.
  `probe.py --at HEAD` would do it.
- `mutate.py` cannot say that a mutant changes nothing. For #0 it could have: the
  program's output was the same over the whole range. Only a person can judge that today.

## 7. Instructions

- `vtr-worker.md`: "Build a changed header template on linux-gcc and linux-clang both at
  its first build." It says header template; I read it so, and a test file went to one
  compiler. It should say every new or changed test file, too.
- "Each mutation run at once after its test" (`tests.md`) and "mutations once at the end"
  (`vtr-worker.md`) pull apart. I followed the second for new entries, which the first
  is right about.

## 8. Recommendations

- agent: a changed test file is built with both compilers before the gate.
- agent: new mutation entries run beside their tests; only reruns wait for the end.
- script: `precheck` compiles the changed `.cpp` files with Clang (`-fsyntax-only`).
- script: `sweep.py`, two versions of a library over the same inputs.
- prompt: for a promise about what is seen or sent, name the form in which it must hold.
