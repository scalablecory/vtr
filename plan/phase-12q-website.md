# Phase 12q: The website

*Milestone numbers below are the ones before 2026-12-28:
[old and new](done/README.md#the-milestones-old-numbers).*

Added on 2026-12-25 at the owner's request: "build a plan phase: a Github Pages website.
it is a showcase of vtr. it should also host the wasm theme studio page. claim the phase
and have a background agent work on it".

What the owner said before that bears on it:
- On the theme studio (2026-12-24): "it should be a static page with no backend. it should
  use wasm, compiled from c++ and running the actual vtr color code client-side.", and "it
  feels genuinely useful, it dogfoods the library, it is an ambitious showcase".
- On showcases (`INTENT.md`): "designed to instantly hook interest with something real",
  and hello-web is the project's current face.

Claude's reading:
- **Who comes:** a C++ programmer who follows a link and gives it a minute. They see what
  vtr is and why it is striking, can touch something, and can pass the link on. It is a
  showcase and not a documentation portal: a list of libraries is no first page.
- **It shows, before it tells.** hello-web leads: one C++ file, and the machine that boots
  from it. vtr's own code runs in the visitor's browser where that is honest, the theme
  studio first. What a browser cannot run, such as an image that boots without an operating
  system, is shown by its recorded screen and its source, said to be a recording.
- **Honest.** The first page says that this is an experiment, written by AI agents and
  reviewed by no person, in words made from the owner's (below). No number without its
  machine and date, no claim that the tree does not back, and nothing that reads as an
  offer to use it: there is no license yet (decision 0001).
- **The page comes before its machinery.** Part 1 is small, by hand where that is quicker,
  and good enough to be online. What the tree knows and a page repeats (a program, a size,
  a table) is read from the tree when the site is built, so that it cannot go stale.
- **Static, and all its own.** No backend, no framework, no font, script or counter from
  elsewhere, no cookies: decision 0238's rule for the studio, for the whole site. It works
  below a path (`/vtr/`), since that is where GitHub puts a project's pages.
- **The site wears what it sells:** its colors are a vtr theme, light and dark, checked by
  the theme library.
- **Turning it on is the owner's step,** since GitHub's setting is in their account and the
  page appears in their name. They are told in a few lines what to press as soon as part 1
  is ready. It waits for no other phase, and not for the studio's open items.
- Not asked for, so not here: a blog, an API reference, visitor counts, a domain of its own.
- Placed in M5c, beside the usage guides and the studio (decided by the lead). It does not
  hold up M5. The alternative was a milestone of its own.

## Part 1: the first page and the studio, ready to be online

*5 done: [in full](done/phase-12q-website.md).*

- [x] Quality, checked and not only looked at: (done: plan/done/phase-12q-website.md)
  - [ ] No person has used it with a screen reader or on a telephone, and no browser but
    Chromium's has shown it.
  - [x] Reduced motion and pages without scripts each have a test: `website_calm_test`
    starts the browser for a person who asks for less motion, and `website_bare_test`
    opens the pages in a frame that runs no script.
    - [ ] The browser itself was not started without scripts: the switch that was
      tried (`--blink-settings=scriptEnabled=false`) did nothing in Edge, so the frame's
      sandbox turns them off.
- [ ] Publishing: a GitHub Actions workflow that builds and checks the site and hands it to
  GitHub Pages, its actions pinned by commit, started by hand until the owner says
  otherwise. `.github/workflows/website.yml` is written, and the lines for the owner are in
  `examples/website/README.md`, "Publish it".
  - [x] The pages hold with a runner's fonts. (done: plan/done/phase-12q-website.md)
  - [x] A run has passed and published (2026-12-25, d01da9165). The next one (2026-12-26)
    failed in `website_lists_test`, which held a runner's own wide letters to the lines of
    narrow ones; it measures the letters now.
  - [x] The run of 2026-12-26 on 966ebfad3 failed in website_first_test: (done: plan/done/phase-12q-website.md)
  - [x] Each page test also runs here in the letters of GitHub's runner (tools/browser/letters.js, the... (done: plan/done/phase-12q-website.md)
    - [ ] Which font a runner takes for each name comes from its public list of packages
      and Chrome's defaults. Nobody has read it on a runner; `logs-and-pictures` of a
      failed run would show it.
    - [ ] Verdana's letters, which `?wide` had, are wider still. Two rules that only they
      need (the room at the right of Contour's chart on a telephone, the studio's room for
      the words on the second color) have no test that sees them go.
    - [ ] The steps `contour`, `settings` and `sound` have not run on a runner. Until each
      has passed there once they stop no publication (`UNTRIED` in `check_site.py`).
  - [x] What a visitor presses moves nothing else on the page: (done: plan/done/phase-12q-website.md)
  - [x] The six pages looked at 390 and 1440 pixels wide, in both kinds of letters, light and dark, and... (done: plan/done/phase-12q-website.md)
    - [ ] No telephone was used: the widths are those of a headless browser. A hand that
      drags in the studio, the bar of the browser that comes and goes, and a file chosen
      on a telephone are untested.
    - [ ] The reader's questions that are open: why Contour's settings are called yellow,
      orange and red (its page does not say that they are the lights of a ZO); "Save it
      with Contour" is pale until a song has played, and says why only further down; in
      the studio the parts are called "Second button" and "Under the pointer", which a
      finger does not have, and the x that takes a line out of the snippet is 21 pixels
      high (the color's own button does the same).

## Part 2: more to see

*5 done: [in full](done/phase-12q-website.md).*

- [ ] First, from part 1's self-review:
  - [x] `tools/browser/look.py` builds a site, serves it and takes named pictures by
    address, size and light or dark, down to a telephone's width; it says which picture
    was not made and leaves no old one behind.
  - [x] `run_page.py --write-expected` shows the difference and writes what a page reports
    into its expected text; a page test can run one of its cases.
  - [ ] A tier runs the site's and the studio's page tests when the theme and color
    libraries, `hal/wasm`, hello-web's program or the pages change. No tier runs the wasm
    preset today, so such a change can break the public site with every tier green.
    `tools/ci/` is asked of the Linux lead first (`plan/briefs/windows-pc-notes.md`). A
    stage for the outer tier, as a patch that was not tried (it goes before `STAGES`, with
    `('site', stage_site)` in `STAGES` and `'site'` at the end of `OUTER` and
    `LAST_LINE`):

    ```python
    SITE = ('examples/website/', 'examples/theme-studio/', 'examples/contour-wav/',
            'examples/hello-web/', 'hal/wasm/', 'libraries/core/fmath/',
            'libraries/core/charconv/', 'libraries/media/color/', 'libraries/media/theme/',
            'libraries/media/contour/', 'libraries/media/wav/', 'libraries/USAGE.md',
            'platforms/support/', 'tools/browser/', 'cmake/vtr-wasm.cmake')

    def stage_site(dl, dry):
        """The website's tests, when what its pages are made of changed."""
        stages = Ledger('stages')
        base, why = tidy_base(stages, 'site', "run of the site's tests")
        changed = changed_since(base)
        if changed is None:
            return 'git cannot diff' if dry else Result('FAIL', 'git cannot diff')
        # A guide has its first program on the page of the libraries.
        touched = [f for f in changed if f.startswith(SITE) or f.endswith('/USAGE.md')]
        if dry:
            return len(touched)
        if touched:
            log = fresh_log('site')
            rc, late = run_cmd([sys.executable, 'examples/website/check_site.py'], log, dl.left())
            if late or rc:
                return Result('left' if late else 'FAIL', 'the website', log, excerpt(log))
        record_tidy_base(stages, 'site')
        return Result('ok' if touched else 'clean', '%d files of the site changed since %s (%s)'
                      % (len(touched), (base or '')[:10], why))
    ```

    All of it took 154 s here, three tests at a time at a load of 22. Without a browser
    the page tests are skips, and the stage says `ok`.
  - [x] A chosen chip in the studio is as wide as before it was chosen (its bold text
    moved the chips after it).
- [ ] A changed guide, board or program that the site does not follow is found by
  linux-gcc's tests: `website_make_test` and `website_lists_make_test` make the pages from
  the tree as it is. A new guide or board needs no edit of the site.
  - [ ] A tier runs the two when only a guide, a board's page or the program changed:
    today it does when the website itself changed, or with the whole tree. It is one
    question with the tier above.
- [x] The guides' titles say to a stranger what the thing is, in the page's list too: 25
  of the PC's guides had a riddle ("bytes that find their own way home" is now "borrowed
  memory that gives itself back when you are done"; 2026-12-27).
  - [ ] The Linux lead's guides are theirs, and `mdns`, `net-config` and `web-server` had
    another worker at the time.
- [x] The routes, on the first page. (done: plan/done/phase-12q-website.md)
  - [ ] The program that measures it is in no checkout: a time in `web_bench` on hello-web's
    own table, read from `hello.cpp` as `routes.py` reads it, so that the number on the page
    has a command. The PC's lead keeps the program until then.
- [x] The error page itself in place of its picture. (done: plan/done/phase-12q-website.md)
  - [ ] Nothing says that the captured page is old when `hello.cpp`'s lines or the page's
    code change: `make_site.py` could hold its source lines against `hello.cpp`.
  - [ ] Scrolling in the frame was not tried on a telephone, only its look at 390 wide.

## Part 3: what the owner asked for next (2026-12-25)

*1 done: [in full](done/phase-12q-website.md).*

- [x] Contour on a file: (done: plan/done/phase-12q-website.md)
  - [ ] `contour_listen`, the guide's example for a listener, still compares by loudness
    (LUFS), against the owner's rule above: match it at the middle too.
  - [ ] The player (`examples/contour-wav/page/live.hpp`, `seconds_kept`) keeps 0.6 s of
    sound for new filters to hear before they are faded to, chosen for the filters before
    decision 0260. 0.15 s passes the test, 0.05 s fails. Find the shortest time that keeps
    a new filter within a thousandth of one that always ran, over all rates and knobs, and
    cut to it: at 192 kHz in stereo that memory is about 920 KB.
  - [ ] Heard in headless Edge alone: no Firefox, no Safari, no telephone, and no person
    has listened to it.
- [x] Each protocol's line lights its own rows: (done: plan/done/phase-12q-website.md)
  - [ ] What it knows is the addresses of the machine's own interfaces and the IPv6 ones
    that the guest took. Behind a NAT the public address is on neither, and nothing on the
    screen can carry it in the user-mode network; another network mode would need a look.
  - [ ] `hello_web_qemu` asks once for `/fail` and once for the POST over TLS, and the
    console may drop a line in a burst: it should not depend on either line. And the web
    host's `connection_status` cuts " TLS" off a text again: it should be given the plain
    version. (From the recording's self-review.)
- [x] The error page: (done: plan/done/phase-12q-website.md)
  - [x] A handler that the compiler inlines has its name, place and source line too, and so has a helper... (done: plan/done/phase-12q-website.md)
    - [ ] GCC at -O2 folds two functions with the same code into one (`-fipa-icf`): of two
      handlers whose bodies are the same word for word, the page can name the other. No
      preset builds a web application so (linux-gcc is not at -O2). Clang folds none.

- [x] hello-web has a page of its own, and the first page previews. (done: plan/done/phase-12q-website.md)
  - [ ] The workflow has not run with it: whether the first page's layout and the way over
    the studio hold with a runner's fonts is shown by the wide letters here alone.
- [x] The root README is the project's front door, and the showing is the site's. (done: plan/done/phase-12q-website.md)
  - [ ] `tools/run.py hello-web` on its default host, `linux`, ends with "cannot listen on
    port 443" for a user who is not root: `--port` moves the HTTP port alone.
  - [ ] The root `CMakeLists.txt` and `CMakePresets.json` say CMake 3.28, and 3.28.3
    cannot generate the tree (`WHOLE_ARCHIVE` in `examples/website/CMakeLists.txt`); 4.5.1
    can. The lowest that can is not known.
  - [ ] The README's installing of tools, QEMU's build among them, was not tried on a
    machine that has none of them.

- [x] The curves in Contour's pictures are smooth. (done: plan/done/phase-12q-website.md)
  - [x] What draws is a library, raster (decision 0268): (done: plan/done/phase-12q-website.md)
    - [x] Faster, in WebAssembly and native. (done: plan/done/phase-12q-website.md)
      - [ ] Ten thin lines in one shape are only as fast as before within a few per cent
        at 1163 x 432: 1.60 ms before and 1.66 now native, 2.15 and 2.20 in the browser.
        At 2326 x 864 they are faster (3.87 and 3.13, 4.60 and 4.12). The time goes where
        the lines lie almost on each other: a column there is cut where its edges end, and
        each slice looks at all of them.
      - [ ] SIMD was not tried. Of a knob's step at 2343 wide, 2.6 ms with its parts
        timed, the module's drawing is 1.1, laying the picture in place 0.4 and
        `putImageData` 0.3. So it would bring a few tenths of a millisecond, for bytes
        that a visitor loads, and the module is near the 40 KB of 1,024 bytes that were
        set for it.
      - [ ] A program that does not know its shape's size draws it twice, once to count,
        about a tenth of the work. A call of `shape` could take the drawing as a function,
        draw into the memory that there is, and only when that is too small ask the
        program's function for `bytes()` and draw again. An agent's idea, for when a
        second program needs it: the drawing has to do the same both times, which cannot
        be checked.
    - [ ] A column with over 64 edges is looked at in 16 places, so the dense wave of a
      sound is off by up to 0.06 of a pixel, and with 20 places for each pixel it takes 16
      s at 1920 x 1080. A way that could be exact and faster: take it apart where nothing
      lies between its edges, as a column of up to 64 is, which needs an order that takes
      no room on the stack; and where they lie over each other, add the part that each
      edge has with its own ends. An agent's idea, not tried.
    - [ ] A program cannot ask beforehand whether a shape will take minutes, as `fits` and
      `bytes` tell it about memory. An agent's idea, not tried: `shape` counts, for each
      edge put in, the columns that it goes through, one addition for each edge, also while
      it only counts and has no memory. The dense wave takes about 4 µs for each such pair of
      an edge and a column, so a program compares the number with a limit of its own.
    - [ ] Corners: a polygon that is filled, and a stroke with a bend that is no curve.
    - [ ] It has not run on a real display.

- [x] Contour's page can play at a loud level, beside the steady one, which stays the first. (done: plan/done/phase-12q-website.md)
  - [ ] Tried in Edge alone, not in another browser or on a phone.

- [x] The numbers under the picture of Contour keep their width, so a turned knob moves nothing. (done: plan/done/phase-12q-website.md)
  - [ ] `website_curves_test_runner` waited 20 s in vain for the first picture of a page,
    once, in a gate with 20 page tests at a time. It did not happen again in 150 runs,
    four page tests at a time, nor with answers up to a second late. A lost connection for
    `contour.js` gives the same failure, but nothing shows that it was one. `until`
    (`tools/browser/page.js`) now names what did not arrive: read that when it fails next.

**Reached when** the parts' items are done and the owner has what they need to turn it on.

## The owner's part

What waits for the owner, and holds up nothing.

- From phase 12q, A rough first page for the owner to see, on this PC, before the work around it:
  - [ ] What the owner says of the page as it is now.
- From phase 12q, hello-web has a page of its own, and the first page previews:
  - [ ] The owner's remarks on it. On hello-web's part (2026-12-26): "in the main static
    app page it says "There is no operating system under it." bold that sentence. it is
    exciting. for the code sample, make a compacted version that shows including something
    low-level and clearly "no-OS" level, the items put route, and a condensed web::run
    line. it's OK if the example scrolls a little and leaves out a lot. the current sample
    just isn't very great. then the text description can say something in the spirit of
    "**There is no operating system under it.** You add the components to your
    application."" And: "i don't want the GIF to change; that's the thing --- i want the
    sample to represent something of what they see there but it doesn't need to be
    complete." On a first version, which also had the line that asks the firmware for the
    screen: "front page: leave out the gop.hpp bit. it feels too forced. the rest is great
    though." On the text under the heading: "lets not oversell what it hasn't done yet
    (booting on physical hardware) -- do still change the line as appropriate though."
    - [x] The sample is hello-web itself, condensed (`examples/website/sample.py`): its
      pieces stand in `hello.cpp`, and no site is made when one is gone. The text says
      that the app boots in a virtual machine, and so do the other pages' summaries.
    - Claude's reading: "the items put route" is `web::post<"/items", add>`, the program's
      own; it has no PUT. The heading "down to the bare machine" stays: the sentence under
      it says that the machine is a virtual one.
- From phase 12q, The curves in Contour's pictures are smooth:
  - [ ] Not seen: other browsers than Edge, a phone, a real screen of more colors, a real
    printer.
- From phase 12q, Contour's page can play at a loud level, beside the steady one, which stays the first:
  - [ ] Nobody has listened to it on the page.
