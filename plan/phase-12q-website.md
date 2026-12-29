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

- [x] A rough first page for the owner to see, on this PC, before the work around it: the
  first screen, hello-web, the way to the studio.
  - [x] The owner's remarks on it (2026-12-25), done on the page the same day:
    - "Lets find a different way to put "It is an experiment, written by AI agents and
      reviewed by no person." block in the header area. Lets not duplicate the "Who wrote
      it, and who checked it" area, and lets make the "Who wrote it, and who checked it"
      feel more like a disclaimer, maybe a little warning icon or something."
    - "I love the live demo gif with highlights. Brilliant. There are some sizes, when it
      moves to stacking instead of side-by-side, where the gif (sizing to take full width
      now) takes up too much of the vertical space."
    - ""Here the same C++ runs in your browser." is a really compact info drop: there's no
      indication wasm is being used before now. In the same spot, call out that this page
      is running VTR in wasm. This section should also call out the high fidelity color
      behind it, that it is not just some HSL picker."
    - Claude's reading: a marker in the header, "AI-written experiment", leads to the
      disclaimer, and only there is it said in full. The recorded screen is bounded by the
      window's height too, and is in sight whenever a line is chosen, from 360 to 1400
      pixels wide and from 600 high. The page says that it runs vtr once the module has
      come. Strips show how light the slider's colors are and those of HSL.
  - [x] The owner on the disclaimer (2026-12-25): "the disclaimer reads a bit too strong
    now. lets soften it. my intent is to show (make better words) "this is made by AI,
    it's riddled with bugs and its code has not been reviewed by a human. it has been
    guided (in places) design by an experienced systems engineer but only so much. this
    isn't intended to be used for professional projects. this is an experiment in
    long-running, autonomous agentic orchestration against hugely complex code bases and
    is intentionally hands-off. please don't misuse it." -- the vibe i want is an honest
    excitement of an experiment with a clear disclaimer that this is not making promises
    it wasn't intended to keep." Claude's reading: the page has words of its own, no
    longer the README's, on a quiet tint.
  - [x] The owner on its words (2026-12-26): "It doesn't represent the project properly.
    The project's challenges are: Present AI with a hugely complex code base. Ask AI to
    orchestrate its own work for long unattended periods. Deliver code that a domain expert
    would consider useful, thorough, and correct. Deliver code that is optimized and
    architected to impress an enthusiast. Deliver APIs that are actually usable in the real
    world, not just in a quick demo. The project's goal is to: Discover the project process
    and organization that allows it to meet all of its challenges. Discover the mechanism
    that allows a human's prompting or steering to be captured with good intent; beating the
    monkey's paw of an agent giving you exactly what you asked for, but something still
    totally wrong. Have as little human steering needed. Have no human code review. The
    statement must acknowledge: This code is full of bugs. Some parts have had more steering
    than others, so quality will be inconsistent. The project is promising any level of
    quality appropriate for professional use. The statement must come off as a warning but
    remain lighthearted. I also don't like the "So enjoy it for what it is" (what follows is
    fine though)". Claude's reading: "is promising" was meant as "is not promising". The
    page, the README (shorter) and `INTENT.md` say it now. On the first version of it (the
    owner, 2026-12-26): "a little less 'conversationally informal': the "How is it going?
    Well..." is weird. I also don't think the monkey's paw statement fits cohesively because
    it's worded like it is describing a solution not a problem"; reworded. Then (2026-12-26)
    "this reads very clunky to me: "The experiment is still running, and this code is full
    of bugs. An experienced systems engineer has steered some parts more than others, so the
    quality is inconsistent""; and of the next one, "it sounds like it's saying the quality
    is inconsistent because of the systems engineer. it sounds weird. decouple quality from
    the system's engineer."; now each is said on its own. "ok that works. my only final ask
    is to not limit the text width within its box; it leaves a bunch of space on the right".
  - [x] The owner on the comparison with HSL (2026-12-25): "the HSL comparison gradient
    should be with the text, not next to the controls."
  - [x] The owner on the sizes (2026-12-25): "for sizes on the website, see how they are
    grouped and decide if there's something more clear. it's odd to have HTTP/3 and QUIC
    grouped together, but HTTP/2 and TCP aren't. then HTTP/1 and URI are grouped. it just
    feels inconsistent." The lead's decision: a row is one thing with a name, the rows
    stand in groups by layer in the wire's order, each group with its sum, and what
    several rows share has a row that says so. The page and the table of
    `showcases/hello-web.md` have the same seven groups
    (`tools/readme_image_parts.json`); on the page a group opens to its rows.
- [x] The first page (`examples/website/page/`): what vtr is in a sentence, hello-web's
  program beside its recorded boot, what is in that image, the studio, the notice. A line of
  the program, chosen, lights up what it did on the recorded screen; a slider gives the page
  another color.
- [x] The theme studio as a page of the site, built from `examples/theme-studio/` with
  nothing copied; below `/vtr/` a design's address, the snippet and a pasted one work.
  - [x] The way back from the studio is in the site's copy alone (part 2).
- [x] The build: `tools/check.py build -p wasm website` makes the site in a directory, and
  its tests serve it from below `/vtr/` in a headless browser (`website_page_test`,
  `website_keys_test`).
- [x] Quality, checked and not only looked at: keyboard, the names a screen reader gets,
  contrast by the theme library, a telephone's width, light and dark, no request to another
  host, no broken link, the first page's weight (797 KB, 731 of them the recording), and
  something to read where scripts or WebAssembly are off.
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
  - [x] The pages hold with a runner's fonts. Its first run (2026-12-25) installed, built
    and started Chrome, and failed: with the wide letters of Linux the studio's rows and
    buttons wrapped and moved. They no longer do, both page tests run with wide letters
    too, and a run that fails leaves its logs and pictures of the pages.
  - [x] A run has passed and published (2026-12-25, d01da9165). The next one (2026-12-26)
    failed in `website_lists_test`, which held a runner's own wide letters to the lines of
    narrow ones; it measures the letters now.
  - [x] The run of 2026-12-26 on 966ebfad3 failed in `website_first_test`: at 320 pixels the
    words under Contour's curve touched in the runner's letters, some pixels wider than any
    here. A narrow window has a shorter word now, the test asks for 16 pixels between them,
    and a run that fails says what failed where everybody can read it.
  - [x] Each page test also runs here in the letters of GitHub's runner
    (`tools/browser/letters.js`, the tests with `_runner` after their name), in place of
    `?wide`. With the page as it was before ba8dff9d5 the new test gives the runner's own
    line of 2026-12-26: "windows: 28, wrong: 320 they are on each other". The tests of the
    page of Contour run in the workflow, those without a sound first, and
    `examples/website/check_site.py` runs here what the workflow runs, from one list.
    - [ ] Which font a runner takes for each name comes from its public list of packages
      and Chrome's defaults. Nobody has read it on a runner; `logs-and-pictures` of a
      failed run would show it.
    - [ ] Verdana's letters, which `?wide` had, are wider still. Two rules that only they
      need (the room at the right of Contour's chart on a telephone, the studio's room for
      the words on the second color) have no test that sees them go.
    - [ ] The steps `contour`, `settings` and `sound` have not run on a runner. Until each
      has passed there once they stop no publication (`UNTRIED` in `check_site.py`).
  - [x] What a visitor presses moves nothing else on the page: the first page's sliders
    and buttons, hello-web's lines, paths and examples, at ten widths and in both kinds of
    letters (`pushes` in `tools/browser/page.js`); Contour's have a test of their own.
    - [x] So does a file on Contour's page: its name, a refusal, one that cannot be played
      and one that needs no room (`website_contour_looks_test`, at ten widths; 2026-12-27).
      What is wrong with a file is said in the room of the words about the level, and its
      name stands where it said that a file stays here.
    - [x] From a fresh reader of the pages (2026-12-26), mended: a board says that code has
      changed since the tested run; RISC-V RV32 says once what it is; the simple boost is
      "as strong as Contour at 60 Hz"; the first page's legend names the thin lines. On a
      telephone "29 Hz" stands beside the red dot, and the table has its pitches below each
      other, so nothing of it is out of sight down to 320 pixels.
    - [x] The same for the theme studio's controls, a wrong color code and the dashboard
      included (`theme_studio_steady_test`, with `pushes`; 2026-12-26).
  - [x] The six pages looked at 390 and 1440 pixels wide, in both kinds of letters, light
    and dark, and read by somebody new to them (2026-12-27): a finger hits the links
    between the pages, the libraries' areas, hello-web's lines and the buttons under its
    screen; in the studio's form the badge stands beside the title and not on it.
    - [ ] No telephone was used: the widths are those of a headless browser. A hand that
      drags in the studio, the bar of the browser that comes and goes, and a file chosen
      on a telephone are untested.
    - [ ] The reader's questions that are open: why Contour's settings are called yellow,
      orange and red (its page does not say that they are the lights of a ZO); "Save it
      with Contour" is pale until a song has played, and says why only further down; in
      the studio the parts are called "Second button" and "Under the pointer", which a
      finger does not have, and the x that takes a line out of the snippet is 21 pixels
      high (the color's own button does the same).
- [x] A short decision record, 0258, a proposal until the owner accepts it: where the
  sources live (the site is a composition: nothing depends on it), what is read from the
  tree, and how it is published.

## Part 2: more to see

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
- [x] The live pieces are the studio and the first page's slider, and no more are added. A
  page on which a visitor breaks a TCP connection of vtr's own was built and shown: commit
  fd11b9463 has it, with its module and what it needed of the wasm toolchain, so nobody
  builds it a second time. The owner on it (2026-12-25): "i'm not sure this tcp page needs
  to be part of the github page. it seems fun but not useful. the libraries page and
  boards page look great." Claude's reading: what stands on the site has to be of use to
  the visitor, and fun alone does not carry a page.
- [x] The libraries (`examples/website/page/libraries.html`): each that has a guide, by
  area, with its sentence, how finished it is, its first program and a link to its guide
  on GitHub, read from the tree, with a search in the page. No guide becomes a page. The
  lead's decision: the page does not say "shippable", which beside the notice of the first
  page reads as a promise; it says "polished" or "rough edges", what that measures, and
  that it is not about bugs. The guides keep their terms.
- [x] The boards (`examples/website/page/boards.html`): 12n's support pages, a square for
  each function by its level, read from the tree.
- [x] Every page has the same way to the others, and the site's copy of the studio has a
  link back; the studio itself, which is served alone elsewhere too, has none.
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
- [x] The routes, on the first page. The owner (2026-12-25): "the github pages site ---
  lets show the routes in another section, noting how they decompose into an efficient
  trie at compile time". The lead's reading: a visitor comes to it to see what the
  compiler makes of a table that they could have written themselves, and that it costs
  next to nothing when the program runs. The router is no trie any more (decision 0259),
  so the section shows its new form: the paths by their length, the character that tells
  them apart, one comparison, and the steps of a path that the visitor types.
  `examples/website/routes.py` works the form out from the text of `hello.cpp` by the
  record's rule, and a test compares it with the compiler's own table.
  - [x] What the owner said of it (2026-12-25): "the routing section is cool. it says "it
    does not begin with /items/" probably because it is processing in sections? but that
    doesn't seem clear from the page." and "if i put in a path of any length, it shows the
    `/items/` text. it makes me worry that `/items/` is being tested for somehow even for
    paths that couldn't match it?" And of a version that explained it: "i think it
    shouldn't even mention `/items/{id}` -- the problem here is that it is printing that
    message for basically everything and maybe that's how the algorithm works but it's
    just not helpful to a person trying to read it. make sure you're thinking of the
    showcase, not being 'technically correct'". So a step is never false, and what the
    server also does and nobody would ask about is left out: `/items/` is named only for a
    path that begins with it, and nearly every path has two or three steps.
  - [x] The compiler's table: a program for the host prints it, read through the web
    library's `vtr/web/testing/table_steps.hpp`, and `website_routes_test` compares it
    with the page's. The site's own build cannot make the table, because the page heap
    refuses a target of 32 bits.
  - [x] The time on the page (9.4 ns, `TIME` in `routes.py`) is the finished router's: hits
    in an order that the processor cannot predict, Clang 20, AMD Ryzen 9 5950X, median of 5
    rounds, load 0.95 (2026-12-25).
  - [x] That time again on the table with `GET /items`, 19 routes: 9.42 ns with Clang, 9.76
    with GCC, on a quiet machine (load 0.95, 2026-12-25).
  - [ ] The program that measures it is in no checkout: a time in `web_bench` on hello-web's
    own table, read from `hello.cpp` as `routes.py` reads it, so that the number on the page
    has a command. The PC's lead keeps the program until then.
  - [x] One path with two methods. The owner (2026-12-25): "the routing example needs a
    demonstration of the same path for two routes, differing only by http method." So
    hello-web itself has `GET /items`, the list of its items, beside `POST /items`: the
    table marks the two methods, and the steps of `/items` say which handler each has. The
    types of `/` and `/ntp` are marked and named in the same way.
  - [x] Its page tests, mutations and fresh readers. A typed path with an escape or
    a character outside ASCII is taken as a browser sends it and the router decodes it.
- [x] The recording's caption says what is there. The owner (2026-12-25), on "no delay
  added": "is actually referencing a prior version of the site that had artificial delay
  and test servers. but saying 'no delay added' here doesn't help the reader. you should
  not add 'we changed to do X' type text like snuck in here, rather should only address
  current state." Every page was read for the same, and three more sentences went.
- [x] The error page itself in place of its picture. The owner (2026-12-25): "the
  exception bit -- instead of an image, lets just put the exception HTML there and limit
  its vertical size a little bit". `tools/screenshots/error_pages.py` keeps the answer of
  `/fail` byte for byte, from the boot that its picture comes from, and the first page
  shows it in a frame of its own, with a limited height.
  - [ ] Nothing says that the captured page is old when `hello.cpp`'s lines or the page's
    code change: `make_site.py` could hold its source lines against `hello.cpp`.
  - [ ] Scrolling in the frame was not tried on a telephone, only its look at 390 wide.

## Part 3: what the owner asked for next (2026-12-25)

- [x] The routes: "the github pages site --- lets show the routes in another section,
  noting how they decompose into an efficient trie at compile time". A section of the
  first page: hello-web's routes and how the compiler tells their paths apart, by length,
  then one byte, then one comparison (decision 0259, whose "For the website" has a text
  and a drawing). It is no trie any more: the owner asked for ways that are not one, and
  this one won.
- [x] Contour on a file: "Add to the github pages site: a page that lets a user select a
  .wav file and it outputs a .wav with contour applied. all client-side with wasm."
  Claude's reading: the file never leaves the browser; the result is what
  `examples/contour-wav` writes for the same settings; a whole album's file works without
  a copy of it in memory; the knobs are Contour's own.

  On the first rough page (the owner, 2026-12-25): "have it show a chart of the frequency
  curve. also, contour is more than a simple frequency boost -- care should be taken to
  describe what makes it unique in its design. also, once i drop a .wav, it would be great
  if you can open up a media player in the page that will play my WAV, and a checkbox that
  lets the user switch live between the original and with contour applied. the original
  would be volume-matched." And on what matched means (the owner, 2026-12-25): "'equally
  loud' would be based on the mid-point. basically i want to make sure it shows off the
  bass/treble boost rather than e.g. the bass being so much louder, it just seems quiet
  compared to the original." Claude's reading: 1 kHz is as loud with Contour as without, and
  where the result would be cut off both are turned down alike.

  On what the page has to say (the owner, 2026-12-25): "'shaped the way one analog circuit
  would shape them' doesn't say anything much." and "is 'hold itself back' part of the
  original smartvektor patent, what made it more than a simple boost?" Then: "great, lets
  make sure the contour page mentions what makes it more than a simple frequency boost.
  what makes it more is truly the only important thing about contour that makes it
  interesting." And: "also think about how you might be able to visualize this, since the
  current charts look just like a simple frequency boost." Claude's reading: what differs
  is measured against an ordinary boost and a common bass knob, and where they are alike
  the page says so; the picture under the headline has all settings of the knob at once,
  Contour's top leaning and the ordinary boost's upright; the player has the ordinary
  boost as a third choice; `hold` is named as our own addition.
  - [ ] `contour_listen`, the guide's example for a listener, still compares by loudness
    (LUFS), against the owner's rule above: match it at the middle too.
  - The owner on when it lands (2026-12-25): "the contour page still isn't in this, when
    will all of it get merged into one?" It is a page of the site, linked from the others.
    Its looks are tested, and a fresh reader has read it.
  - [ ] The player (`examples/contour-wav/page/live.hpp`, `seconds_kept`) keeps 0.6 s of
    sound for new filters to hear before they are faded to, chosen for the filters before
    decision 0260. 0.15 s passes the test, 0.05 s fails. Find the shortest time that keeps
    a new filter within a thousandth of one that always ran, over all rates and knobs, and
    cut to it: at 192 kHz in stereo that memory is about 920 KB.
  - [ ] Heard in headless Edge alone: no Firefox, no Safari, no telephone, and no person
    has listened to it.
  - [x] A demo song, and one switch (the owner, 2026-12-25): "find me a really good public
    domain or appropriately creative commons song, modern trance or dubstep, that will
    showcase Contour. I'd like the Contour page to be able to upload a WAV or to use this
    default song, so there's no friction to try it out. most people don't have WAVs
    available and wouldn't be bothered the steps to get one. i'd also like the contour
    page to allow the user to flip between "off", "simple EQ type frequency boost" and
    "contour"." The page has both: one press plays the song, the switch has three
    positions whose middle is equally loud, and the chart, its table and the saved file
    follow it. The owner on the songs: "i think i prefer Represent the Game and Coven of
    Witches. i can't tell much difference from simple boost and contour -- it is very
    subtle." Both are in: the button plays the first, and a second one changes to the
    other. A minute of each, AAC at 192 kb/s, 1.4 MB, fetched when it is asked for.
  - [x] The page on the library as decision 0260 fitted it: the owner chose by ear ("the
    zo options sound great"; of orange against a boost as strong at 60 Hz, "yes orange
    sounds better than simple"). It opens at orange, with yellow, orange and red as places
    on the bass knob, and one picture has Contour at all settings, the way of its peak,
    and the simple boost, which stands at 60 Hz. A second one has the points measured on a
    ZO2. Measured with the page's player and both songs at orange: Contour gives 25 to 45
    Hz 5.5 and 3.1 dB more than the simple boost, and 140 to 300 Hz 2.0 and 2.1 dB.
  - The level (Claude's reading of "equally loud"): found for a file with the bass knob at
    its end, so that neither the switch nor that knob changes it. The demo songs play 10.9
    and 11.9 dB below the file; the page says to turn the volume up. The alternative, a
    level for each setting, would move the voices at each turn of the knob.
  - The treble as strong as the bass ("set the same peak limit for treble as bass."): its
    knob names the peak and its pitch, up to 14.9 dB at 17,000 Hz. It has a level of its
    own, the same for all three places of the switch and every bass, so that nobody's song
    is quieter for a treble that is not turned up. At its end the demo songs play 12.9 and
    11.9 dB below the file; the page says so beside the knob when a song needs it.
  - The picture has five of the six measured settings: at the lowest the unit still does a
    little, and Contour's knob at 0 does nothing.
- [x] Each protocol's line lights its own rows: "on the github page app, when i click the
  `web::https{}` line it highlights a QUIC handshake. i'd expect it to highlight the
  HTTP/1 requests over TLS? https should highlight the TLS ALPN and the HTTP/1 requests,
  h2 should highlight the TLS ALPN and the HTTP/2 requests, and h3 the same for quic/h3."
  And: "i'd like to see http/1 over TLS and plaintext in the example both, actually." The
  recording ends with a few requests of each kind over new connections; the log says
  `HTTP/1.1 TLS` for the one over TLS; `website_make_test` holds the rows to the requests.
  On addresses: "it is OK to show real addresses so long as they are local, just don't
  show my public IP in the gif": `tools/screenshots/recording.py` refuses a capture that
  shows one it knows.
  - [ ] What it knows is the addresses of the machine's own interfaces and the IPv6 ones
    that the guest took. Behind a NAT the public address is on neither, and nothing on the
    screen can carry it in the user-mode network; another network mode would need a look.
  - [ ] `hello_web_qemu` asks once for `/fail` and once for the POST over TLS, and the
    console may drop a line in a burst: it should not depend on either line. And the web
    host's `connection_status` cuts " TLS" off a text again: it should be given the plain
    version. (From the recording's self-review.)
- [x] The error page: "The exception page needs to be beautified a bit, it sticks out on
  the pages site". Claude's reading: the page itself, which `libraries/net/web` sends when
  a handler throws, and not only its picture here; the text version for `curl` stays.
  Landed: a page that says first what was thrown and while handling what, then the calls
  that led there, the application's shaded with file, line and source line, the platform's
  folded; the same as text at its end and for `curl`; switches for the page and for the
  source lines, at run time and when compiling. +3,168 bytes in hello_web (kvm-x86_64),
  +4,256 (qemu-aarch64); none in a program without the page.
  - The owner on the first drafts (2026-12-25): "i like the fail page. help me understand
    the two halves. to me it looks like i'm seeing two exceptions." and "the exception
    page really doesn't make that clear. fix that. also just look at UX in general --
    would any other changes make it more usable, more pleasant, more obvious to a learner,
    showcase well?"
  - The owner on source lines (2026-12-25): "show the source lines. this should be
    runtime-configurable and compiletime configurable". Claude's reading: on by default
    for a program with the page. Compile time: one switch, after which neither the text
    nor the code that shows it is in the program. Run time: a plain value in the page's
    state object, set at start or while the program runs, and one of the same kind for the
    page as a whole.
  - [x] A handler that the compiler inlines has its name, place and source line too, and
    so has a helper inlined into it, as a call of its own. In a program whose page has
    symbols the router calls each handler from a function that is the handler's alone:
    Clang makes one block of two inlined handlers' throws, even of different types, and
    that block is neither's. +3,584 bytes in hello_web.efi (kvm-x86_64; its sections' code
    +1,536, its functions +1,377; qemu-aarch64's functions +1,520), the table of calls 658
    to 927 bytes; none without the page (`hello_minimal`, `hello_web_events`, and the same
    code of `web_bench`). In web_bench's generated router with such a page, at -O2, 1038.7
    to 1039.4 instructions per request with GCC, 778.7 to 780.5 with Clang. Not built:
    `-mllvm -enable-tail-merge=false`, +21 KB in hello_web.
    - [ ] GCC at -O2 folds two functions with the same code into one (`-fipa-icf`): of two
      handlers whose bodies are the same word for word, the page can name the other. No
      preset builds a web application so (linux-gcc is not at -O2). Clang folds none.

- [x] hello-web has a page of its own, and the first page previews. The owner
  (2026-12-26): "github pages app: give the hello-web demo its own page. make the index
  page have short previews of hello-web, theme studio (as it does today already), and
  contour (which it does not mention)." `hello-web.html` has all that the first page said
  of hello-web. The first page has three previews of about one weight: a piece of
  hello.cpp beside the opening of the recording, the color section, and Contour's curve on
  one knob, without a sound. The way between the pages is the same on all of them, the
  studio's copy included.
  - Claude's reading: the notice stays on the first page alone, and the mark in each
    page's header leads to it; the first page has a heading that says what vtr is; on a
    narrow window the hue slider stands before the text that explains it.
  - What the first page loads before a visitor scrolls: 457 KB, where it was 919; the
    studio's module (524) and Contour's (61) come when their section is near.
  - `website_page_test` is `website_first_test` and `website_hello_test` now.
  - [ ] The workflow has not run with it: whether the first page's layout and the way over
    the studio hold with a runner's fonts is shown by the wide letters here alone.
- [x] The root README is the project's front door, and the showing is the site's. The
  owner (2026-12-26): "have a background agent update the readme.md to be less of a
  showcase (that is more the github pages app now). make it link to the live page
  (`https://scalablecory.github.io/vtr/`). and just rethink the README.md in general: make
  sure it is appropriate for the project, well structured, cohesive." What vtr is, the
  site, the notice, the areas, a first program (`tests/consumer/first/`, which
  `consumer_first` builds from outside the repository), building and testing, booting an
  image, where it stands. `tools/usage/usage.py check` holds its code blocks to the files.
  - [ ] `tools/run.py hello-web` on its default host, `linux`, ends with "cannot listen on
    port 443" for a user who is not root: `--port` moves the HTTP port alone.
  - [ ] The root `CMakeLists.txt` and `CMakePresets.json` say CMake 3.28, and 3.28.3
    cannot generate the tree (`WHOLE_ARCHIVE` in `examples/website/CMakeLists.txt`); 4.5.1
    can. The lowest that can is not known.
  - [ ] The README's installing of tools, QEMU's build among them, was not tried on a
    machine that has none of them.

- [x] The curves in Contour's pictures are smooth. The owner (2026-12-26): "the Contour
  live charts showing the curves are anti-aliased, and i am curious if they are blending
  the AA using linear light because it looks somewhat rough", and then: "simply the curved
  lines are what i'm looking at currently. see if you can have them blend AA properly."
  The browser mixes the numbers of the colors, not light: a pixel half covered by black on
  white is 127 to 129, where light gives 188. With a graphics card (Edge, D3D11) the edge
  of a line has 5 grays, and its middle wanders by up to 0.28 of a pixel. Now vtr draws
  them (`examples/website/ink/`): 213 to 215 grays, 0.005 of a pixel, 187 to 188. The
  curve goes through the computed values unrounded, as smooth pieces, in the SVG too. The
  owner, on seeing it (2026-12-26): "the new curve rendering looks fantastic".
  - Claude's reading: only what an edge covers in part is mixed as light. Inside, the
    translucent shapes keep the browser's color, or the area would be brighter in the dark
    and pink in the light, and another than its name in the legend. The lines have the
    widths that they had; on light they look a little thinner, on dark a little heavier.
  - It costs more than the SVG did: `examples/website/README.md` has the sizes, and a
    frame of the moving curve took 1.4, 1.8 and 2.2 ms at scales of 1, 1.5 and 2, where it
    was 0.9 (headless, with the card, the machine not quiet).
  - [x] What draws is a library, `raster` (decision 0268): how much of each pixel a stroke
    or an area covers, in memory of the caller's. The owner (2026-12-26): "once the current
    changes making them render properly are done and pushed, immediately start on this new
    componentization part." The site's 392 compared pictures are the same to the bit. The
    module is 32.8 KB, where it was 26.3: any number of crossings, gaps, far places, and
    sharp bends, whose outer side was cut off.
    - [x] Faster, in WebAssembly and native. The owner (2026-12-26): "then, once
      componentization is done and pushed, start an optimization path testing both wasm
      and native to make it run faster." On a quiet machine (Ryzen 9 5950X, Edge headless,
      2026-12-27), the page's script for a step of the bass knob: 3.2 ms before and 1.6
      now at 1163 wide, 6.8 and 2.3 at 2343; with the line moving too 3.9 and 2.0, 8.5 and
      3.3; the moving line alone 1.0 and 0.9, 2.3 and 1.5. What draws
      (`website_ink_bench`), in ms, before and now:

      | | native | browser |
      |---|---|---|
      | knob, 2326 x 864 | 8.19, 1.54 | 6.54, 2.03 |
      | knob, 1163 x 432 | 1.60, 0.69 | 2.12, 0.98 |
      | moving line, 2326 x 864 | 0.55, 0.23 | 0.56, 0.30 |
      | moving line, 1163 x 432 | 0.19, 0.13 | 0.25, 0.18 |

      The aim was a third for the knob and half for the line (Claude's, not the owner's).
      The large picture is there or nearly; the small one is at 43 and 46 % for the knob and
      69 and 71 % for the line, where the call and the mixing of what changed are most of
      what is left, and a quarter of a millisecond is nothing that a person feels. The
      changes: only the rows that change are drawn anew, colors are mixed by table, and a
      column between two sides is worked out at once and not by slices. The module has 40.2
      KB, where it had 32.8.
      - Tried and dropped: fewer slices for thousands of edges (up to 3 times as fast, and
        a dense wave off by up to 0.24 of a pixel); a coarser look at crossings (0.4 %);
        keeping the page's computed styles (0.2 to 0.3 ms, but old colors can stay); an
        edge's heights kept from one look to the next (nothing in the browser).
      - [ ] Ten thin lines in one shape are only as fast as before within a few per cent
        at 1163 x 432: 1.60 ms before and 1.66 now native, 2.15 and 2.20 in the browser.
        At 2326 x 864 they are faster (3.87 and 3.13, 4.60 and 4.12). The time goes where
        the lines lie almost on each other: a column there is cut where its edges end, and
        each slice looks at all of them.
      - [x] The site's 392 pictures of two builds are compared, and the page's steps
        timed, by `examples/website/tests/curves_tool.py`, one command each (its README,
        "After a change to the curves"; `website_curves_tool_test`; 2026-12-27).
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
    - [x] An exactly upright side, of a line, a flat end or an area, lies where it is
      told, to 0.001 of a pixel (`raster_input_test`).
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

- [x] Contour's page can play at a loud level, beside the steady one, which stays the
  first. The owner (2026-12-26): "Contour should have Z as a mode optionally. this seems
  like something handled via another library though - Contour flows floating point into
  that, and that thing applies the -3dB + smooth reduction if more is needed. no need to
  "remember"." It is `audio::headroom` (decision 0264), under the words of
  `contour-windows`, steady and loud. The rest is Claude's reading:
  - One `headroom` hears Off, Simple boost and Contour as one sound, so they sink
    together. At `orange` "Coven Of Witches" is 3.0 dB down for its first five seconds,
    8.7 after 12 and 10.3 from 20 on, and "Represent the Game" 3.4 after one, 7.4 after 5
    and 10.5 after 20: with each position of the switch, within 0.2 dB, but where a
    limiter presses the peaks in the first seconds. With one for each, Off would stay 3 dB
    down and be 7 dB louder than Contour, and the louder one sounds better.
  - The limiter works on what is heard alone. So Off is as it would sound by itself, and
    Contour is pressed until there is room: from second 1 to 15 it is over 1 dB below its
    level for 13.7 and 15.9 % of the time in the two songs, by 6.8 and 5.3 dB at most. The
    page says it.
  - A jump in the song keeps the level, so that a passage played again is as loud as
    before; a pause of over two seconds and another song begin anew. For a song that needs
    less than 3 dB of room, loud is as steady, never softer.
  - The edge of a jump or a short pause is a peak, too, and can take the level down for
    good: with loud steady tones by up to 1.8 dB. In the two songs it hardly does. Against
    the same places faded out and in over 50 ms, 160 jumps and pauses at `orange` and red,
    the movement at rest, cost 0.21 dB at most and 0.01 on average. With the movement all
    the way up, 2 of 80 cost more than 0.3 dB, 0.98 and 0.32. A fade of 3 or 10 ms at the
    edge does not help there (0.93 and 0.84), so there is none.
  - A saved file has the steady level, and the page says so: the way down depends on the
    knobs, jumps and pauses while it played. The other way is a file that sinks from its
    first second on, as a song does that is played through.
  - An audio block of the player costs 5 % more at the steady level than before, and 2.6
    times as much at the loud one: 3.5 and 8.6 µs of the 2,667 that it lasts (natively,
    two channels, 48 kHz, the machine not quiet). The module grew from 49 to 55 KB.
  - [ ] Tried in Edge alone, not in another browser or on a phone.

- [x] The numbers under the picture of Contour keep their width, so a turned knob moves
  nothing. "+18.3" made the table wider than "+9.7", and in windows of a few widths (943
  to 952 with the runner's letters here, 829 with this system's) it got a scroll bar then,
  which pushed the page down by 15 pixels. `website_contour_looks_test` compares the
  table's width at each setting now, not only the places at ten widths of the window.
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
