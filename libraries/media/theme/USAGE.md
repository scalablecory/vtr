# theme: a whole color theme from one color

You have a brand color. A program needs forty more: a background and three strengths of
text on it, a button with its label, its hover and its pressed state, a red that means
trouble, and all of it again for the dark mode. Some of the pairs will be hard to read,
and you hear about those from a user.

This library works the others out from the one, and the compiler checks the pairs that
belong together: each text on the three surfaces, each label on its button, each status
text on its own tint. Here is the violet `#6d28d9` with nothing else said:

![A small form in light and dark: buttons, a field, and success, warning, danger and info
badges](examples/theme_picture.svg)

If you need three colors and have a designer, write the three down; `contrast` from
[`color`](../color/USAGE.md) checks them. A palette that somebody made by hand (Radix,
Tailwind) suits a page whose brand color may bend to it, Okabe-Ito or ColorBrewer a chart
that stands alone, and CSS's `color-mix()` a page that only wants a tint or two. This
library is for a color you cannot choose, and for a program that has no browser.

## A first program

It prints a style sheet, light and dark, that a page can use as it is.

<!-- example: examples/theme_first.cpp -->
```cpp
// Makes a style sheet with a light and a dark theme from one color. The compiler works the
// colors out and checks them, so the program only prints the text.
#include <cstdio>
#include <vtr/theme/css.hpp>

namespace theme = vtr::theme;
using namespace theme::roles;

constexpr auto look = theme::from(0x6d28d9);
constexpr theme::checked<look> colors;

int main() {
  constexpr auto sheet = theme::css_sheet<colors, ground, surface, text, accent, on_accent>;
  std::fwrite(sheet.data(), 1, sheet.size(), stdout);
}
```

<!-- output: examples/theme_first.out -->
```text
:root{color-scheme:light dark;--ground:#f6f5fa;--surface:#fbfbfd;--text:#191623;--accent:#6d28d9;--on-accent:#ffffff;}
@media(prefers-color-scheme:dark){:root{--ground:#0e0d14;--surface:#17161e;--text:#f0eff4;--accent:#6d28d9;--on-accent:#ffffff;}}
```

`from` takes the color and gives a recipe; `checked` is the theme of a recipe. A page uses
the sheet with `var`: `button { background: var(--accent); color: var(--on-accent); }`.

The names in `roles` say what a color is for. The ones you need first:

- `ground`, `surface`, `raised`: the page, a card on it, and a menu above that;
- `text`, `text_soft`, `text_faint`: three strengths, all readable; `disabled` is not;
- `accent`, `on_accent`, `accent_hover`, `accent_active`: the main button and its label.
  It has your color, or a shade of it where yours would be lost on the page, as a dark
  brown is in the dark theme; `brand` is always yours exactly;
- `second` and its like: another button, in the partner of your color;
- `success`, `warning`, `danger`, `info`: each with `on_`, `_tint` and `_text`, as in
  `danger_text`, which is for `ground`, `surface`, `raised` and `danger_tint`;
- `border`, `outline`, `focus`: a quiet divider, the edge of a field, the focus ring.

[`role.hpp`](include/vtr/theme/role.hpp) lists the rest. `using namespace theme::roles`
brings in short words; where you have a `text` of your own, write `roles::text`. Leave the
names out of `css_sheet` and you get all of them.

In C++, `colors[accent][now]` is one color, where `now` is `theme::light` or
`theme::dark`: `.code` is `0xrrggbb`, `.css()` is the text, and
`.pixel<vtr::color::b8g8r8x8>()` is the word of a framebuffer. The role is a constant, and
the mode need not be. To choose between two roles while the program runs, choose between
two colors: `gone ? colors[text_soft][now] : colors[text][now]`.

Give the focus ring a gap (`outline-offset: 2px`). It often has the color of the button,
and touching it, it cannot be seen.

(`examples/theme_picture.cpp` draws the picture above.)

### What the compiler does not say

A theme with text that cannot be read does not compile. Some things are worth knowing and
no fault, and about those the compiler says nothing. Ask for them once, when you choose
the colors: put `.no_remarks()` at the end of the recipe, and remarks are errors. For the
violet, GCC says

`dark theme, a remark: accent #6d28d9 on raised #22202a has contrast 2.25, and a mark
needs 3.0; give it an outline`

The label on that button is readable; it is the button's edge that is faint on a dark
menu. Give it an outline or let it be, and take `.no_remarks()` out again. To read the
remarks as a list, call `theme::remarks`, as in
[Let the user pick the color](#let-the-user-pick-the-color).

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Put your own colors where they matter

A logo has two colors, warning labels have a red that legal chose, the page is white, and
black at night for an OLED screen. Give those, and the rest makes room for them.

<!-- example: examples/theme_brand.cpp#look -->
```cpp
constexpr auto look = theme::from(0x6d28d9)
                          .partner(0xffb300)                    // the second color of the logo
                          .with(danger, 0xb00020)               // the red of our warning labels
                          .with(theme::light, ground, 0xffffff) // a white page
                          .with(theme::dark, ground, 0x000000); // black, for an OLED screen
constexpr theme::checked<look> colors;
```

Before and after:

<!-- output: examples/theme_brand.out -->
```text
light
  ground       #f6f5fa -> #ffffff
  surface      #fbfbfd -> #ffffff
  border       #dcdce0 -> #e0dfe1
  accent       #6d28d9
  second       #c79200 -> #ffb300
  danger       #ae0718 -> #b00020
  danger-hover #990012 -> #9a001b
  danger-text  #ae0718 -> #b00020
  success      #1c8742
dark
  ground       #0e0d14 -> #000000
  surface      #17161e
  border       #2e2d35
  accent       #6d28d9
  second       #c79200 -> #ffb300
  danger       #d7272c -> #b00020
  danger-hover #c5041b -> #c2222f
  danger-text  #f84b48 -> #ed5153
  success      #3fb663
```

A color given with `with` is used exactly. The brand and the partner are kept as `brand`
and `partner`; `accent` and `second` are those colors unless they would not stand out or
could carry no text. What comes from a color follows: at night the red's hover is now a
lighter version of your red.

A page of your own is one line. The card and the menu follow it, whichever of `ground`,
`surface` and `raised` you give: on a white page they are white too, and `border` tells
them apart; on the grey of an editor, such as `0x282a36`, each is a little lighter, in the
same hue. The black page left them as they were, since they were lighter already. In the
same way `success`, `warning`, `danger` and `info` make room for the one that you give.

"Readable" here means that it meets WCAG's 4.5. On a dark ground that ratio is generous,
so the library's quiet text goes beyond it; your own color on black may pass and still be
hard to read. Look at it.

Without a second color, the library takes one from the other side of the color wheel.
`.partner(theme::harmony::analogous)` takes a neighbour instead, for a calm theme; there
are `triad`, `split_complement` (the usual) and `complement` too.
`.contrast(theme::level::high)` asks for more contrast everywhere: 7 for text instead of
4.5.

## Use three colors

Three people share a calendar, and each wants to find their own day at a glance. Every
harmony but the complement has two partners, and `.third()` takes the other one:

<!-- example: examples/theme_calendar.cpp#look -->
```cpp
constexpr auto look =
    theme::from(0x6d28d9).partner(theme::harmony::triad).third(); // the triad's other color
constexpr theme::checked<look> colors;
```

![One day in light and dark, a column for each of three people: what is fixed is a filled
block, what is only an idea a tinted one](examples/theme_calendar.svg)

`third` has what `second` has. The exam is `third` with `on_third` on it, the visit to the
library `third_tint` with `third_text`; `third_hover` and `third_active` are for when it
is a button.

`.third(0x0ea5e9)` takes a color of yours. Without one, the third is found, and becomes a
little lighter or darker until nobody, color blind or not, takes it for `accent`, `second`
or `danger`. Next to a `partner` of your own it is the hue farthest from both. Your own
stays as it is, and a remark says who would mix it up with what. A complement is a single
color: `.third()` does not compile there, and `.third(0x0ea5e9)` does.

A grey brand has no hue to start from. Its second color is then a blue, or the hue that
the grey leans to, and the third a quieter color, so that one of the three leads.

Three are hard enough to use: most programs need `accent` for the one thing to do and
`second` for the rest. For more than three, or for things of equal rank such as the lines
of a chart, take a set (`theme::categories`, in the next part). A set does not avoid the
three by itself: say `.clear_of({accent, second, third})`.

## Add the colors of your own program

A theme knows buttons, not meeting rooms. A role of your own is a name and a rule, and it
is derived like the others.

<!-- example: examples/theme_lanes.cpp#roles -->
```cpp
constexpr theme::role track{"track"};
constexpr theme::role_set room{"room", 6}, over{"over", 6};

constexpr auto look =
    theme::from(0x0f766e)
        .add(track, theme::mix(surface, text, 0.08) // from the surface a little towards the text
                        .carries(text_soft))        // which has to be readable on it
        .add(room, theme::categories()              // six of equal weight
                       .clear_of({danger, warning, success, info}) // which mean something else
                       .readable_on(track, theme::for_marks))
        .add(over, theme::mix(room, track, 0.55).decorative()); // each room's color, faded
constexpr theme::checked<look> colors;
```

`mix(a, b, 0.55)` goes from `a` a little more than half of the way to `b`. The library
knows which text lies on its own surfaces, and not which lies on yours:
`.carries(text_soft)` says that the word "free" will stand on the track, and has that
contrast checked. Name every text you put there, `{text, text_soft}`. Without it a remark
asks what the track is for.

`readable_on` is the same promise from the other side: it moves the colors until each has
that contrast on the track. `theme::for_marks` is the contrast for what is seen and not
read: 3. It takes several roles, `{surface, track}`, and more than one call adds up.

A set is an array in the program, one for each mode, here with a color for the meetings
still to come and a faded one for those that are over:

<!-- example: examples/theme_lanes.cpp#draw -->
```cpp
void draw(theme::mode now, int hour) {
  const auto rooms = colors.all<room>()[now], faded = colors.all<over>()[now];
  for (const auto& [in, from, to] : meetings)
    bar(in, from, to, to <= hour ? faded[in] : rooms[in]);
}
```

![Six rooms, each with its color, the past meetings faded](examples/theme_lanes.svg)

A room has the same hue by day and by night, so "the purple room" stays purple. In a style
sheet the members count from 0: `--room-0` to `--room-5`. A name that the sheet does not
have is no error in CSS; the browser just drops the color.

The faded bars are for the eye only, and `.decorative()` says so: by day they have a
contrast of 1.6 on the track, enough for a hint and not for a word.

The six have one lightness, so none looks more important. The price is that hue alone
cannot keep that many colors apart for people who are color blind. Here a remark says that
the blue of room 3 and `info` look alike to some of them, though not to others. That is
fine with labels, as the rooms have. Where color is the only clue, as in a line chart,
write `theme::distinct()` instead of `theme::categories()`: up to three lightnesses,
farther apart when there are several colors to keep clear of. Beside the four statuses
that is enough for up to six colors; beyond that add a label, a dash or a marker.

## Write the style sheet in `oklch()`

The sheet above has colors of 24 bits, the ones that your program has too. The theme was
worked out finer than that. `unrounded` keeps what it had, for a page with gradients or a
screen of 10 bits a channel:

<!-- example: examples/theme_oklch.cpp#sheet -->
```cpp
constexpr theme::unrounded<look> exact;
constexpr auto sheet = theme::css_sheet<exact, ground, surface, text, accent, on_accent>;
```

<!-- output: examples/theme_oklch.out -->
```text
:root{color-scheme:light dark;--ground:oklch(0.972 0.006 292.581);--surface:oklch(0.988 0.003 292.581);--text:oklch(0.21 0.025 292.581);--accent:oklch(0.49067 0.24123 292.581);--on-accent:oklch(1 0 0);}
@media(prefers-color-scheme:dark){:root{--ground:oklch(0.165 0.014 292.581);--surface:oklch(0.205 0.016 292.581);--text:oklch(0.955 0.006 292.581);--accent:oklch(0.49067 0.24123 292.581);--on-accent:oklch(1 0 0);}}
```

It is the same theme: each color, rounded to 24 bits, is the one of `checked<look>`, and a
color that you gave is the one you gave. Do not expect to see a difference on a plain
screen. The contrasts are checked again for these numbers, just as they are written.

Lightness and chroma have five digits and the hue three. That is enough to get each of the
16.7 million colors of 24 bits back, and what is cut off is less than a third of a step on
a screen of 12 bits a channel. Zeros at the end are left out.

A browser from before 2023 does not know `oklch()` and drops such a color. The program
takes about twice as long to compile. While it runs, `derive_unrounded(look)` gives both
modes, for `write_css`.

## Use a color that sRGB does not have

Phones and many monitors show stronger greens, reds and oranges than sRGB has. If the
green of your brand is one, give it as it is:

<!-- example: examples/theme_wide.cpp#look -->
```cpp
constexpr auto look = theme::from(theme::p3(0x00c26e));
constexpr theme::checked<look> colors;
```

`p3` takes six digits of Display P3, as a design program shows them for that space.
`theme::rec2020(0x...)` and `theme::oklch(0.70165, 0.22602, 158.12)` work too, and all of
them also in `partner` and `with`. You get two themes, one for sRGB screens and one for P3
screens, or three when a color needs Rec. 2020. Each is checked. The style sheet has all
of them, and a browser takes what its screen can show:

<!-- example: examples/theme_wide.cpp#sheet -->
```cpp
constexpr auto sheet = theme::css_sheet<colors, ground, accent, on_accent>;
```

<!-- output: examples/theme_wide.out -->
```text
:root{color-scheme:light dark;--ground:#f3f7f4;--accent:#00c06f;--on-accent:#071b0f;}
@media(prefers-color-scheme:dark){:root{--ground:#0a100c;--accent:#00c06f;--on-accent:#071b0f;}}
@supports(color:oklch(0 0 0)){
@media(color-gamut:p3)and (prefers-color-scheme:light){:root{--accent:oklch(0.70165 0.22602 158.12);}}
@media(color-gamut:p3)and (prefers-color-scheme:dark){:root{--accent:oklch(0.70165 0.22602 158.12);}}
}
a button is #00c06f, or (0.000 0.761 0.431) of P3
```

Only the colors that differ are there twice. A page that switches light and dark itself
writes `write_wide_css_properties` after `write_css_properties`, with the same selector.

Your green stays your green: where a label on it would be hard to read, the label changes.
Colored text loses a little of its strength instead, because it has to be readable also on
a screen that says it has P3 and then cuts the color.

On an sRGB screen you cannot see whether this worked. On a P3 screen, Edge and Chrome may
still show the page in sRGB, until a picture on it has more colors than that. Put
`theme::css_options{.wide_pixel = true}`, as a `constexpr` variable, among the arguments
of `css_sheet`, and the sheet brings such a picture, of one pixel. Turn it on when the
page has no wide picture of its own and the strong color matters to you. It uses
`:root::after`, and your content security policy must allow `data:` for pictures.

We tried it with a square of the nearest sRGB green inside a field of the P3 green, on an
HDR monitor, in Edge 159 on Windows and in no other browser. The person who looked said on
2026-12-25: "i see the duller pixel in 1, and it goes away when taking the pixel away".
From Chromium's source, a part of the page that has a layer of its own, such as one that
is being animated, may still be cut to sRGB; nobody has confirmed that by eye.

Many HDR monitors say that they have P3 when they can show more; `.rec2020_on_hdr = true`
sends them the colors for Rec. 2020.

A program that draws by itself reads the same colors with `on`:

<!-- example: examples/theme_wide.cpp#draw -->
```cpp
constexpr auto button = theme::on<vtr::color::display_p3, colors>[accent][theme::light];
constexpr auto lit = vtr::color::clip(button.as<vtr::color::display_p3, float>());
std::printf("a button is %s, or (%.3f %.3f %.3f) of P3\n",
            colors[accent][theme::light].css().c_str(), lit[0], lit[1], lit[2]);
```

The compiler needs about twice the time for a P3 theme, and nearly three times for one of
Rec. 2020. A theme of plain colors is the one it always was.

## Write to a terminal

A terminal takes your color as it is, or has 256 colors, or 16 that its user chose. The
library finds the nearest of them:

<!-- example: examples/theme_terminal.cpp#codes -->
```cpp
// Prints what goes between "\x1b[" and "m" to write in a color.
void print_codes(theme::hex color) {
  const unsigned red = color.code >> 16, green = color.code >> 8 & 255, blue = color.code & 255;
  std::printf("  with 24 bits    38;2;%u;%u;%u\n", red, green, blue);
  std::printf("  with 256 colors 38;5;%d\n", theme::terminal256(color));
  const int n = theme::nearest(color, theme::xterm16);
  std::printf("  with 16 colors  %d\n", n < 8 ? 30 + n : 82 + n);
}
```

<!-- output: examples/theme_terminal.out -->
```text
passed
  with 24 bits    38;2;63;182;99
  with 256 colors 38;5;71
  with 16 colors  32
failed
  with 24 bits    38;2;248;75;72
  with 256 colors 38;5;203
  with 16 colors  91
```

There is no sure way to ask a terminal which of the three it is. By custom, `COLORTERM` is
`truecolor` or `24bit` for the first, and `TERM` ends in `256color` for the second; let an
option of your program overrule both.

With 16, "nearest" is a guess, since nobody knows what the user's red is. Use the
`_text` roles there, and keep the word beside the color.

## Let the user pick the color

The same functions run in your program. Here a person types a color, and gets a dark theme
and what is worth knowing about it:

<!-- example: examples/theme_picker.cpp#choose -->
```cpp
// The dark theme for a color that somebody typed, or nothing when it is no color.
std::optional<theme::palette> choose(std::string_view typed) {
  const auto code = vtr::color::parse_hex_code(typed);
  if (!code)
    return std::nullopt;
  const auto look = theme::from(theme::hex(*code));
  const auto colors = theme::derive(look, theme::dark);
  for (const auto& each : theme::remarks(look, colors)) {
    const auto words = theme::describe(each);
    std::printf("  %.*s\n", static_cast<int>(words.size()), words.data());
  }
  return colors;
}
```

<!-- output: examples/theme_picker.out -->
```text
#1E88E5
  button #1e88e5, its text #091725
2b1700
  accent #7f674c, not #2b1700, which would not stand out from the surfaces; .with(accent, 0x2b1700) insists
  button #7f674c, its text #ffffff
#e11d2e
  accent #e11d2e is close to danger #d62250; where both are buttons, give one of them an outline or an icon
  button #e11d2e, its text #ffffff
plum
  not a color: write it as #1f78b5
```

Whatever they type, the text is readable. The brown was too dark for a button on a dark
page, so the button is a lighter shade of it. `write_css` writes a style sheet from such a
theme. Nothing allocates, and `derive` takes about a tenth of a millisecond on a Ryzen 9
5950X, so it keeps up with a slider ([the numbers](README.md#benchmarks)). On a small
stack, read [how much it takes](README.md#limits-and-frames) first.

## Keep the compile time in one file

The compiler does all this work, and it takes a few seconds in every file that declares a
`checked` theme. In a larger program, let one file do it. The others get plain numbers:

<!-- example: examples/app_colors.hpp -->
```cpp
// The colors of the program, for all its files. The theme is in app_colors.cpp.
#pragma once

#include <cstdint>

struct app_colors {
  std::uint32_t ground, text, accent, on_accent, failed, on_failed; // 0xrrggbb
  std::uint32_t lane[4];                                            // to draw on the ground
};
extern const app_colors day_colors, night_colors;
```

<!-- example: examples/app_colors.cpp -->
```cpp
// The only file of the program that includes the theme library.
#include "app_colors.hpp"
#include <vtr/theme/checked.hpp>

namespace theme = vtr::theme;
using namespace theme::roles;

constexpr theme::role_set lane{"lane", 4};
constexpr auto look = theme::from(0x6d28d9).add(
    lane, theme::categories().clear_of(danger).readable_on(ground, theme::for_marks));
constexpr theme::checked<look> colors;

consteval app_colors pick(theme::mode now) {
  app_colors out{.ground = colors[ground][now].code,
                 .text = colors[text][now].code,
                 .accent = colors[accent][now].code,
                 .on_accent = colors[on_accent][now].code,
                 .failed = colors[danger][now].code,
                 .on_failed = colors[on_danger][now].code,
                 .lane = {}};
  for (int i = 0; i < lane.count; ++i)
    out.lane[i] = colors[lane[i]][now].code;
  return out;
}

constexpr app_colors day_colors = pick(theme::light), night_colors = pick(theme::dark);
```

That second file takes about 2 seconds with GCC 14 and about 4 with Clang 20
([measured](README.md#benchmarks) on a Ryzen 9 5950X that was also doing other work); a
file that includes only the header takes a few hundredths. The program holds two constants
of 40 bytes, and no code of the library; a test checks that.

## When it goes wrong

What you gave the library can be an error. What it chose is one only where a set has more
colors than there is room for, so that two of them would be the same. The error names both
colors, the numbers and a shade that would do. With `.with(text_soft, 0x9a9a9a)` in the
recipe, GCC says

`static assertion failed: light theme: text-soft #9a9a9a on ground #f6f5fa: contrast 2.59,
needs 4.5; #707070 has it`

The offered shade settles that pair, and is for the color that you gave; where that is the
second of the two, the error names it again. Or say that you mean it:
`.exempt(text_soft, ground)` leaves out that one pair.

A role that the theme does not have, or a color with seven digits, stops the compiler too,
with `the_theme_has_no_such_role_add_it_to_the_recipe` or `a_color_has_six_digits` in the
error. A color with three digits does not: C++ cannot see how many there were, so `0xfff`
is the blue `#000fff`. Write all six.

A color that not even Rec. 2020 has is refused too, and the error has the nearest one that
sRGB has. An error about "P3 screens" or "a screen with fewer colors" is about a theme
that has colors beyond sRGB: the pair is readable in the plain theme, and is not there.

At run time nothing fails or throws: `check` returns the findings, and an editor can offer
the way out:

<!-- example: examples/theme_repair.cpp#repair -->
```cpp
auto look = theme::from(0x6d28d9).with(theme::light, text_soft, 0x9a9a9a);
for (const auto& each : theme::check(look, theme::derive(look, theme::light))) {
  const auto words = theme::describe(each);
  std::printf("%.*s\n", static_cast<int>(words.size()), words.data());
}

if (const auto better = theme::repair(look, theme::light, text_soft)) {
  const auto color = better->value.css();
  std::printf("use %.*s? it is %.2f away\n", static_cast<int>(color.size()), color.data(),
              better->moved);
  look = look.instead(theme::light, text_soft, better->value);
}
```

<!-- output: examples/theme_repair.out -->
```text
text-soft #9a9a9a on ground #f6f5fa: contrast 2.59, needs 4.5; #707070 has it
text-soft #9a9a9a on surface #fbfbfd: contrast 2.72, needs 4.5; #747474 has it
text-soft #9a9a9a on raised #ffffff: contrast 2.81, needs 4.5; #767676 has it
use #707070? it is 0.14 away
nothing is wrong now
```

`repair` looks at the whole theme, and gives the shade of that role that leaves the fewest
findings and adds none. Check again afterwards: some may remain, and it can return
nothing. The distance is in Oklab: about 0.02 can just be seen, between large patches that
are not nearly black.

What stays yours is where the colors go. The library promises that `text` is readable on
`ground`, `surface` and `raised`, not on a photograph. It promises nothing for `disabled`,
which is faint on purpose, for `text_faint` on a tint, or for one badge on another. Color
blindness is simulated, by a model of the average eye. A status needs a word or an icon
beside its color.

## Testing your program

There is nothing to simulate, and a theme that compiles has passed its checks. For a pair
that no rule names, add a check of your own to the recipe. This one asks that everybody
can tell the main button from the dangerous one, for which there is otherwise a remark:
`.require(theme::apart(accent, danger, 0.05))`.

The same recipe gives the same colors on every compiler and processor vtr is tested on. A
theme made at run time needs one compiler flag for that
([Known hazards](README.md#known-hazards)).

A later version of the library may derive better colors. To hear about it, keep the
fingerprint: print `theme::fingerprint(look)` once and add `.expect(0x...)` with it to the
recipe. When the library's own roles would then get other colors from your seeds, the
program does not compile, and the error has the new number. Of sets it covers two samples,
so a change to how they are chosen is noticed as a rule and not always. Your overrides and
additions do not change it. It adds up to 1.4 seconds to the compile time.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The colors and their checks are ready to use: thousands of brand colors were derived in
both modes and none broke a requirement. What needs work is the cost of compiling it.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `consteval app_colors pick(theme::mode now)` breaks 1: keeping the theme in one file
  means copying each color by hand into a struct. Wanted: `struct app_colors :
  theme::table<ground, text, accent, lane> {};`, filled by the library.
- "Compiling a theme takes seconds" breaks 4: every file that declares a theme pays it.
  Wanted: under half a second.
