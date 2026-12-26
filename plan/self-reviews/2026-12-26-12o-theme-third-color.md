# Self-review: a third color in the theme library and the studio's module

1. **Header.** 2026-12-26, `plan/phase-12o-theme-studio.md` (the owner's third color),
   branch `worktree-agent-a205c65f3212d3f53`, last commit `fe4396e0c`. The lead accepted it
   and merges it as a part of the branch of the studio's page, so this is written before
   that merge: what fails after it is not in here.
2. **Process.** The library came first, with a sweep over thousands of brands before its
   rules were fixed: that found the step aside in lightness, and nothing in the rules
   changed after its commit. The studio should have begun with the question of what a
   choice does ("does Neighbor bring a third?"). I built "Triad alone", the owner saw it
   and wanted all three, and about 27 edits were made anew.
3. **Inefficiency.**
   - The gate took 19 min 38 s of the 20 allowed. It ran the page's tests on a branch
     whose page could not pass them, which I knew before I started it.
   - The first mutation run's oracles began four minutes in, at a load over 20, and I
     could build nothing until it ended.
   - The dependency checks ran while I started a mutation run in the same tree. They
     passed, but could have read a mutant: a verdict to be lucky about.
4. **Rework.**
   - Five mutants lived: 4 of the library's 31, 1 of the studio's 18. Three needed an
     input that reaches the line (an override that would have moved, text that only its
     tint carries, a wide color that is stronger), one a check of a note's words, and one
     a test that compiles, since only the compiler goes that way.
   - A test said that a kept second color stays to the bit. It is rounded to its hex where
     sRGB has it, and I corrected the test twice before I printed the two colors.
   - `campaign.py --merge` replaced the seeds by 891 new files and deleted 242, the named
     ones of others too. I put the committed ones back.
   - "Board meeting" touched the edge of its block in the guide's picture. Only looking at
     the picture showed it.
5. **The work product.** The third's rules are a table of their own beside the core's, so
   a theme without one is the same to the bit. In the studio, `third_from` has three
   states and the link's checks two functions for what cannot be said; a refusal in one
   place would be simpler, and is not worth a change now. A given third color that is lost
   on the page moves, and a found one steps aside: two reasons to move, and a person sees
   only the remark.
6. **Scripts and tools.** `compare.sh`, a scratch script, compared output, object code and
   compile time of a program under old and new headers. `probe.py --same-code` compares two
   sources, not two revisions of the headers: a `--base-rev`, as `insn.py` has, would have
   done most of it.

   **For the quiet window**, the compile time with a third color. It uses no preset: the
   compilers of `linux-gcc` and `linux-clang` are called directly with -O2, which is not
   those presets' own set of flags. In `build/probe/plain.cpp`:

   ```cpp
   #include <cstdio>
   #include <vtr/theme/css.hpp>
   namespace theme = vtr::theme;
   using namespace theme::roles;
   inline constexpr auto look = theme::from(0x6d28d9).partner(theme::harmony::triad) THIRD;
   inline constexpr theme::checked<look> colors;
   int main(int argc, char**) {
     std::puts(theme::css_sheet<colors>.data());
     return static_cast<int>(colors[accent][argc > 1 ? theme::dark : theme::light].code & 1);
   }
   ```

   From the root of the checkout, three times each, with `-DTHIRD=` and with
   `'-DTHIRD=.third()'`, then all of it with `/usr/bin/clang++-20`:

   ```sh
   time /usr/bin/g++-14 -std=c++23 -O2 -ffp-contract=off -Wno-c++26-extensions \
     $(find libraries -type d -name include -printf '-I%p ') '-DTHIRD=.third()' \
     -c build/probe/plain.cpp -o build/probe/plain.o
   ```

   One run each at a load of 17 to 21, only to show that the command works: GCC 2.6 s
   without and 3.1 s with, Clang 4.0 and 4.7 s. My report's numbers (5.4 to 6.6 s, and
   11.3 s for Clang with a third) are from a load of 25 to 32 and should not be used.
7. **Instructions.** The worker file says of a fuzz target "`--merge` adds what it found
   to the committed corpus". It also deletes seeds, named ones included. And "the gate
   names all components" has no word on a component of which another worker has the other
   half: there the gate can only fail.
8. **Recommendations.**
   - [tool] `campaign.py --merge` keeps seeds whose names are not hashes, and says how many
     files it adds and deletes before it does.
   - [tool] `probe.py --same-code` against the headers of a base revision.
   - [agent] The sentence on `--merge` says that it replaces the corpus.
   - [prompt] When two workers share a component, the brief says who gates it, and after
     which merge.
   - [prompt] A choice that a person makes on a page is put to the lead as a table (each
     choice, what it does) before it is built.
