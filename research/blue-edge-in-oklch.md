# The hard edge at blue in an OKLCH color picker

**The answer.** The edge is real, and it is no bug. Draw every hue as strong as a screen can
show it, and just before pure blue the picture jumps. It takes two things together: the
corner of the screen's range of colors where blue sits, and a color space that knows which
colors look like the same blue. When a pure blue fades, the paler colors that people still
call the same blue run almost along the wall of that range. A picker that goes by hue looks
along the wall: on one side of it the wall is close, on the other it is far away. Color
spaces that keep blue blue have the edge, or nearly. Those that let blue drift to purple do
not. So it is less a quirk of OKLCH than the price of getting blue about right.

- **Observed:** 2026-12-24. Web pages were read on that date; the W3C text is the Candidate
  Recommendation Draft of 2026-12-17.
- **Sources:** in [Earlier work](#earlier-work) and [Sources](#sources), each marked read or
  only found.
- **Reproduced:** yes. `research/blue-edge-in-oklch/blue_edge.py` prints every number here
  that is not credited to somebody else, in under 20 seconds, and draws the figures with
  `--figures`. The formulas and data are in `spaces.py` beside it, checked against published
  values at each run.

## What is seen

![The picker's field in Oklch, and the part near blue in Oklch and in CIELAB](blue-edge-in-oklch/field.svg)

The field runs through the hues from left to right and from dark to light upwards. *Hue* is
the angle that says red, green or blue; *chroma* is how far a color is from grey. Each place
shows the largest chroma that the screen has at that hue and lightness. The space is Oklab,
and OKLCH is Oklab written with a hue angle and a chroma. The person who saw it wrote: "i can
see a sudden shift in color about 70% of the way through (left to right) in the blues". Blue
is at hue 264 of 360, which is 73 %.

(The figures hold ordinary sRGB colors, so your screen's own range limits what they show. For
P3 and Rec. 2020 they draw lines, not colors.)

## The wrong guesses

**A bug, or rounding?** No. The search for the largest chroma agrees with a second method
that walks along the wall instead, and with a formula (below). Oklab's matrices with more
digits, as CSS prints them, change nothing in the digits shown here.

**"Blue is just that much more saturated"?** Half true. A *gamut* is the set of colors that a
screen can make: a solid with six colored corners, red, yellow, green, cyan, blue and
magenta. Blue's corner does stick out, in every space tried here. But the solid has no gap.
P3, a wider gamut with *the very same* blue, has a much milder edge, so blue alone is not the
reason.

## The measurement

Largest chroma at blue's own lightness, by degrees from blue's hue:

| Space, gamut | -5 | -1 | -0.1 | +0.1 | +0.5 | +5 | blue |
|---|---|---|---|---|---|---|---|
| Oklab, sRGB | 0.176 | 0.229 | 0.259 | 0.275 | 0.312 | 0.299 | 0.313 |
| Oklab, P3 | 0.229 | 0.290 | 0.319 | 0.323 | 0.322 | 0.310 | 0.323 |
| Oklab, Rec. 2020 | 0.249 | 0.300 | 0.326 | 0.338 | 0.380 | 0.359 | 0.383 |
| CIELAB, sRGB | 98.6 | 125.2 | 132.9 | 133.1 | 130.3 | 107.7 | 133.8 |

A slope means nothing without the interval it was taken over. The steepest one near blue, in
percent of blue's chroma per degree:

| | over 1.2° (one column of the picker) | 0.1° | 0.01° | 0.001° |
|---|---|---|---|---|
| Oklab, sRGB | 22 | 135 | 951 | 8226 |
| Oklab, Rec. 2020 | 18 | 111 | 809 | 7126 |
| Oklab, P3 | 10 | 14 | 15 | 15 |
| CIELAB, sRGB | 6 | 7 | 7 | 7 |

P3 and CIELAB settle down: a steep hill. In sRGB and Rec. 2020 the number grows without end:
a cliff. To the eye the contrast is smaller, since within one column of the picker P3 climbs
about half as much as sRGB.

![Largest chroma against hue near blue, for three gamuts](blue-edge-in-oklch/chroma-by-hue.svg)

## The geometry

Cut the solid flat at blue's lightness. Around blue the cut has two sides. On one, the red
light is at zero and a little green is mixed in; on the other, green is at zero and a little
red is mixed in. The picker stands on the grey axis and looks outwards along a ray, one for
each hue.

![The slice of sRGB at blue's lightness in Oklab, and its corner unrolled](blue-edge-in-oklch/slice-oklab.svg)

The side with no red comes back from blue almost along the ray itself. In sRGB it even
*leans over* it, by 0.16 degrees. The right-hand drawing shows this, with the angle stretched
flat. A ray in that thin strip leaves the gamut, crosses a sliver of colors that sRGB lacks,
and meets the gamut again just before blue. At chroma 0.29 on blue's own ray, sRGB would need
a red light of -0.0007.

So is it a jump or only a very steep climb? **Both.** Up to the lean's outermost point the
largest chroma climbs, with a slope that grows without bound, to 92 % of blue's. There the
wall turns back, and the next ray runs on to the far side, at 100 %. Rec. 2020 leans by 0.22
degrees and jumps from 93 % to 100 %. In P3 nothing leans, and nothing jumps.

Two oddities follow. The ray at blue's exact hue first leaves sRGB at chroma 0.266, though
blue itself has 0.313: a picker that stops at the first exit cannot show pure blue at pure
blue's own hue. And between the two sides of the jump lie real sRGB colors, from `#0027ef` to
`#0000ff`, that no column shows. They share their hue, to 0.16 degrees, with others that the
picker shows instead.

**Why it reaches down to black.** Dim a color by scaling its linear light by *k*, and Oklab
multiplies its lightness and both color axes by the cube root of *k*. The hue stays. So all
pure blues, from `#0000ff` to black, sit at one angle, and the edge is a straight vertical
line at every lightness below blue's, always with the same percentages.

## The condition, for any gamut

That scaling rule gives a test that needs no search. If brightness does not change hue, hue
belongs to a point of the *x, y chromaticity diagram*, the flat map of colors without their
brightness. There a gamut is a triangle, and "all colors with blue's hue" is a curve through
its blue corner. Whether the wall leans over the ray is the same as whether the curve leaves
blue *outside* the triangle's side.

![Lines of one hue leaving blue in the chromaticity diagram, with the sides of three gamuts](blue-edge-in-oklch/hue-lines.svg)

For Oklab, let *l* be the three cone values of blue, the first matrix *M* times blue's X, Y
and Z. Let *k* = *a* · (row *b* of the second matrix) - *b* · (row *a*), with blue's own *a*
and *b*. Then the curve leaves blue along the line *n* · (x, y, 1 - x - y) = 0, where
*n* = Σ *k*ᵢ *l*ᵢ^(-2/3) · (row *i* of *M*). The side to green lies inside that line or
outside it:

| Gamut | hue line at blue | side to green | difference | predicted | found |
|---|---|---|---|---|---|
| sRGB | 76.39° | 74.48° | -1.91° | jump | jump |
| P3 | 76.39° | 79.66° | +3.27° | none | none |
| Rec. 2020 | 89.68° | 87.03° | -2.65° | jump | jump |

That is why P3 differs. Its blue and its hue line are sRGB's, but its *green* is further to
the left, so the side turns away from the line. Keep sRGB's red and blue and move only its
green, from x = 0.300 to 0.281: there the side touches the line, and further left the jump is
gone. Rec. 2020 has another blue, near the edge of what an eye can see. Its hue line rises
almost straight up, and its side lies just to the right of it. The edge is back.

In a space where dimming does shift the hue, the line has to be taken at constant lightness.
With that, the sign of the difference tells jump from no jump in all 21 cases tried: seven
spaces, three gamuts.

## Is the other side "truly" stronger?

Yes. These are the two colors on either side of the jump, 0.02 degrees of hue apart,
`#0027ef` and `#0300ff`:

- 0.030 apart in Oklab, where CSS Color 4 takes 0.02 as just noticeable;
- 3.2 apart by CIEDE2000, the industry's formula for color differences. A typical degree of
  hue in the same row is 0.45, and the degree with the jump in it 7.0;
- 2.3 apart in CAM16-UCS and 0.014 in JzAzBz, two newer spaces.

The second color has more chroma in all seven spaces, by 4 to 14 %. So the blues are truly
different, and the stronger one is truly stronger. What is odd is only that they stand side
by side. The path between them through the gamut is smooth, but it runs in a direction that
the picker's hue axis cannot show.

## Blue is alone, and yellow is the nearest

In Oklab, yellow is steep on *both* sides: 18 and 20 % of its chroma per degree in sRGB, and
up to 35 % in Rec. 2020. But it has no jump, and yellow is a mix of two lights: below its own
lightness it is no longer a corner, so its peak is one point and not a line down to black.
Red, green, cyan and magenta change by at most 8 % per degree. None of them leans, in any of
the three gamuts.

## Is this what you get when you just have "OK"?

That was the next question, and it deserves the plain answer: no. More complex spaces have
the edge too, and the space made most directly from people's judgments of hue has it worst.

In 1995 Hung and Berns asked people to match paler blues to a strong one until the hue looked
the same. The white dots in the last figure are their results for blue. The dots at three
quarters and at half strength lie on sRGB's side, or within 0.005 of it. No color space is
involved. **The people in that experiment, not Oklab, put the line of one blue along sRGB's
wall.**

| Space | chroma left 1° before blue: sRGB | P3 | Rec. 2020 | jump in | spread of the observers' one blue |
|---|---|---|---|---|---|
| IPT | 58 % | 74 % | 61 % | all three | 3.0° |
| JzAzBz | 83 % | 93 % | 96 % | none | 3.2° |
| ICtCp | 73 % | 88 % | 87 % | sRGB | 3.3° |
| Oklab | 73 % | 90 % | 78 % | sRGB, Rec. 2020 | 5.6° |
| CIELUV | 92 % | 94 % | 95 % | none | 7.3° |
| CAM16-UCS | 98 % | 98 % | 99 % | none | 10.7° |
| CIELAB | 94 % | 94 % | 95 % | none | 13.7° |

The last column is the standard deviation of the hue angle over those four blues, which an
ideal space would give one angle. The four spaces that do well there are the four that drop
most in sRGB. IPT was made for even hues. A degree is not the same step in every space, and
this is one experiment with four points, so read the order and not the decimals.
Published tests agree about blue. Zhao and Luo (2020), with new observers, found IPT and
JzAzBz better than CIELAB and CAM16-UCS, "especially in the blue region". Li and Luo's paper
of 2024 calls the lines of constant hue in the blue region of CIELAB and CAM16-UCS "strongly
curved".

**What CIELAB pays** is well known: lighten its blue at a constant hue and it turns purple.
CSS Color 4 says so of the hues from 270 to 330.

![sRGB blue lightened at one hue in Oklab, JzAzBz, CAM16-UCS and CIELAB](blue-edge-in-oklch/tints.svg)

**CAM16-UCS** is the most complex of these, and it has no jump. But its blue tints lean to
lavender. The observers' palest blue is at 258 degrees in it, and the strong one at 281; in
Oklab the pair is at 257 and 266, a drift of the same kind but smaller. It also needs to know
the room: how bright, and what surrounds the screen. A dim or a brighter room changed the
spread above by less than 0.5 degrees. And it costs more: 20.7 ms for the 11,273 color pairs
that Li and Luo timed in MATLAB, against 2.9 for CIELAB and 1.9 for IPT.

**JzAzBz** is the best compromise here: good hue, and no jump. But in sRGB it only just
misses one (0.7 degrees), so its slope at blue is 75 % of the chroma per degree. It softens
the edge and does not remove it. It also works with absolute light, so one must say how bright
white is. ICtCp works so too.

### The crease is another matter

Drawn in CAM16-UCS the field has no jump, and one still sees a dark line at blue. That is a
*crease*: the chroma climbs to blue on one side and falls on the other (2.5 and 0.4 % per
degree), so two smooth walls meet at an angle there. Every primary has such a line; look at
red in the first figure. The crease belongs to the screen's lights, and no space removes it.
The jump belongs to the space and the gamut together. Blue is by far the darkest of the
primaries, which may be why its crease shows as a dark line. That last part is a guess.

## What one can do, and what it costs

- **Leave it.** It is true to the screen. It looks like a defect.
- **Lower the limit near blue**, so that it climbs gently. If it may climb by 5 % of blue's
  chroma per degree, blue keeps 77 %; by 2 %, 65 %. The price is the strongest blues, which
  then need another way in: a chroma slider, or a typed value.
- **One limit for all hues.** At blue's lightness that is chroma 0.077, a quarter of blue's.
  Smooth, and dull.
- **Give the hues near blue more width.** A steep climb then gets more columns; a true jump
  stays a jump however wide. The person who saw the edge tried this: "it makes blue have way
  too much representation on the gradient".
- **Another space.** CIELAB or CAM16-UCS removes the jump and brings back purple tints.
  JzAzBz softens it.
- **Fill a box**, as Ottosson's Okhsl and Okhsv do: saturation counts up to about the
  strongest color of each hue. That hides empty places, but the strongest colors are still
  the gamut's, so we expect the edge to stay (not tested).

Other OKLCH pickers mostly show the limit as it is. The one by Evil Martians leaves holes
where the screen has no color, and its authors explain that each hue has its own maximum.

**For vtr:** the picker of [the theme studio](../plan/phase-12o-theme-studio.md) stays in
Oklab, with its limit smoothed near blue. `max_chroma` in `vtr/color/gamut_edge.hpp` returns
the first exit, 0.266 at blue's own hue; its README names that hazard, and this is the reason.

## Earlier work

The pieces were known, blue's among them:

- **Ottosson, "A perceptual color space for image processing"** (2020), read. While he fitted
  Oklab, "the blue colors folded in on themselves slightly, resulting in a non-convex sRGB
  gamut", and he added a constraint against it. We read this as the reason why sRGB's blue
  sits so near the limit. A fold of 0.16 degrees is left.
- **Ottosson, "sRGB gamut clipping"** (2021), read. His code warns of "some blue hues where
  the dS/dh is close to infinite" (S is chroma over lightness), and the text names "sharp
  ridges of high chroma" and proposes a smoothed gamut.
- **Ottosson, "Okhsv and Okhsl"** (2021), read: saturation in HSLuv "does not vary smoothly
  due to the uneven shape of the sRGB gamut".
- **CSS Color 4**, sections 9 and 14, read in part: CIELAB's purple, and gamut mapping that
  allows for concave surfaces. **CSS working group issue 7071** (2022), read in part: "the
  transition to blue has a very sharp transition" when mapping in Oklch.
- **Two open-source pickers**, `color-tools` and `color-taylor` (2026), their notes read: both
  found that the ray through sRGB's blue leaves at 0.266 and comes back at 0.313.

We found no earlier account that compares gamuts, gives the condition on the side to green, or
sets the edge beside the observers' data. That was a handful of web searches in English, not
a survey of the literature.

## Proven, measured, guessed

- **Proven** from the formulas: all pure blues share one Oklab hue; the condition above, for
  spaces built like Oklab (matrix, power, matrix).
- **Measured** by the script: every table; that there is a jump in sRGB and Rec. 2020 and none
  in P3; the 21 cases.
- **Measured by others:** the four blues of 1995. They had another screen and another white
  (illuminant C), which the script converts to D65, and there are steps of a quarter between
  them. They show that the line runs *near* the wall, not on which side of it: a jump or only
  a steep hill for an ideal space is open.
- **Guessed:** that good hue and the edge go together beyond these seven spaces; the reason
  for the crease's darkness; what Okhsl's box does to the edge.

## Sources

Read: [Oklab](https://bottosson.github.io/posts/oklab/),
[gamut clipping](https://bottosson.github.io/posts/gamutclipping/) and
[Okhsv and Okhsl](https://bottosson.github.io/posts/colorpicker/) (Ottosson);
[CSS Color 4](https://www.w3.org/TR/css-color-4/), for the more exact matrices and the
quotations; [issue 7071](https://github.com/w3c/csswg-drafts/issues/7071), three of its
messages;
[BT.2020-2](https://www.itu.int/rec/R-REC-BT.2020) and
[SMPTE ST 2113](https://pub.smpte.org/pub/st2113/st2113-2018.pdf), for the primaries;
Hung and Berns' tables ([Zenodo 3367463](https://zenodo.org/records/3367463)); Li and Luo,
Optics Express 32(3), 3100 (2024), sections 1 and 3;
[Evil Martians on OKLCH](https://evilmartians.com/chronicles/oklch-in-css-why-quit-rgb-hsl);
[color-tools](https://github.com/lehotskysamuel/color-tools) and
[color-taylor, pull request 147](https://github.com/redlamp/color-taylor/pull/147).

Read as an abstract only: Zhao and Luo, "Hue linearity of color spaces for wide color gamut
and high dynamic range media", JOSA A 37(5), 865 (2020).

Only found: Hung and Berns' paper itself (Color Research and Application 20(5), 285, 1995);
the papers of IPT (Ebner and Fairchild, 1998), JzAzBz (Safdar et al., 2017) and CAM16 (Li et
al., 2017), BT.2100 for ICtCp, and IEC 61966-2-1 for sRGB. The constants of the four spaces were compared with the `colour` library's
source, and its test values come out here. A search extract from the JzAzBz paper gives the
spread of the same blue data as 13.2 for CIELAB and 9.9 for CAM16-UCS; the script gets 13.7
and 10.7, and we do not know how that paper treated the white.
