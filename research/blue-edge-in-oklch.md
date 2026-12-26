# The hard edge at blue in an OKLCH color picker

**The answer.** The edge is real, and it is no bug. Let a picker go out from grey at every
hue until the screen runs out of color, and right beside pure blue the picture jumps. It
takes two things together: the corner of the screen's range of colors where blue sits, and
a color space that knows which colors look like the same blue. When a pure blue fades, the
paler colors that people still call the same blue run almost along the wall of that range.
A picker that goes by hue looks along the wall: on one side of it the wall is close, on
the other it is far away. Of the seven color spaces tried here, the four that agree best
with people about blue have the edge in sRGB, as a jump or as a steep climb; the three
that let blue drift to purple hardly have it. So it is not a quirk of OKLCH alone. As far
as seven spaces can tell, it is what an sRGB picker pays for getting blue about right.

- **Observed:** 2026-12-24. Web pages were read on that date and the day after; the W3C
  text is the Candidate Recommendation Draft of 2026-12-17.
- **Sources:** in [Earlier work](#earlier-work) and [Sources](#sources), each marked read or
  only found.
- **Reproduced:** yes. `research/blue-edge-in-oklch/blue_edge.py` prints every number here
  that is not credited to somebody else, in under 20 seconds, and draws the figures with
  `--figures`. The formulas and data are in `spaces.py` beside it, checked against published
  values at each run.

## What is seen

![The picker's field in Oklch, and the part near blue in Oklch and in CIELAB](blue-edge-in-oklch/field.svg)

The field runs through the hues from left to right and from dark to light upwards. *Hue*
is the angle that says red, green or blue; *chroma* is how far a color is from grey. The
space is Oklab, and OKLCH is Oklab written with a hue angle and a chroma. At each place
the picker starts at grey, turns the chroma up and stops where the screen first has no
such color. That chroma is the **first exit**. Nearly everywhere it is also the **largest
chroma** that the screen has at that hue and lightness. Beside blue it is not, and both
have an edge there.

The person who saw it wrote: "i can see a sudden shift in color about 70% of the way
through (left to right) in the blues". Blue is at hue 264 of 360, which is 73 %.

(The figures hold ordinary sRGB colors, so your screen's own range limits what they show. For
P3 and Rec. 2020 they draw lines, not colors.)

## The wrong guesses

**A bug, or rounding?** No. At one lightness and hue, each light of the screen is a cubic
polynomial in the chroma, so the way out can be solved for instead of searched. A second
method, which walks along the wall, agrees to eleven digits. The matrices that CSS uses
for Oklab, computed anew and different from the fourth digit on, move the first exit by
0.0001 at most.

**"Blue is just that much more saturated"?** Half true. A *gamut* is the set of colors
that a screen can make: a solid with six colored corners, red, yellow, green, cyan, blue
and magenta. Blue's corner does stick out, in every space tried here. But the solid's
walls have no break there. P3, a wider gamut whose blue is the same but for being a little
brighter, has a much milder edge, so blue alone is not the reason.

## The measurement

The first exit at blue's own lightness, by degrees from blue's hue, and blue's own chroma:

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

![The first exit against hue near blue, for three
gamuts](blue-edge-in-oklch/chroma-by-hue.svg)

## The geometry

Cut the solid flat at blue's lightness. Around blue the cut has two sides. On one, the red
light is at zero and a little green is mixed in; on the other, green is at zero and a little
red is mixed in. The picker stands on the grey axis and looks outwards along a ray, one for
each hue.

![The slice of sRGB at blue's lightness in Oklab, and its corner unrolled](blue-edge-in-oklch/slice-oklab.svg)

The side with no red comes back from blue almost along the ray itself. In sRGB it even
*leans over* it, by 0.16 degrees. The right-hand drawing shows this, with the angle
stretched flat. A ray in that thin strip leaves the gamut, crosses a sliver of colors that
sRGB lacks, and enters the gamut again shortly before blue's chroma. So in the strip there
are two answers to "how far?", and each of them jumps, at its own place:

| Oklab | the first exit jumps at | from, to | the largest chroma jumps at | from, to |
|---|---|---|---|---|
| sRGB | +0.16° | 92 %, 100 % | blue's hue | 85 %, 100 % |
| Rec. 2020 | +0.22° | 93 %, 100 % | blue's hue | 86 %, 100 % |
| P3 | nowhere | | nowhere | |

Up to its jump the first exit also climbs, with a slope that grows without bound: a cliff
at the top of a hill.

At blue's exact hue the first exit is at chroma 0.266, `#0031e5`, though blue itself has
0.313. A picker that stops there cannot show pure blue at pure blue's own hue, nor, over
the next 0.16 degrees, the colors from `#0000ff` to `#0027ef`, which lie behind the
sliver. One that looks for the largest chroma shows blue, and jumps higher. The sliver
itself is nothing that an eye could see: at chroma 0.29 on blue's own ray, sRGB would need
a linear red light of -0.0007, where 1 is full red. Forgive so small an error, and the
first exit becomes the largest chroma.

**Why it reaches down to black.** Dim a color by scaling its linear light by *t*, and
Oklab multiplies its lightness and both color axes by the cube root of *t*. The hue stays.
So all pure blues, from `#0000ff` down to just above black, sit at one angle, and the edge
is a straight vertical line at every lightness below blue's, always with the same
percentages.

## The condition at blue, for any gamut

That scaling rule gives a test that needs no picker. If brightness does not change hue,
hue belongs to a point of the *x, y chromaticity diagram*, the flat map of colors without
their brightness. There a gamut is a triangle, and "all colors with blue's hue" is a curve
through its blue corner. The wall sets out from blue leaning over the ray exactly when
that curve leaves blue *outside* the triangle's side.

![Lines of one hue leaving blue in the chromaticity diagram, with the sides of three gamuts](blue-edge-in-oklch/hue-lines.svg)

For Oklab, let *l* be the three cone values of blue, the first matrix *M* times blue's X,
Y and Z. Let *k* = *a* · (the second matrix's row for *b*) - *b* · (its row for *a*), with
blue's own *a* and *b*: that is how a change of the cones turns the hue. Then the curve
leaves blue along the line *n* · (x, y, 1 - x - y) = 0, where *n* = Σ *k*ᵢ *l*ᵢ^(-2/3) ·
(row *i* of *M*). The side to green lies inside that line or outside it, by angles too
small to see in the figure:

| Gamut | hue line at blue | side to green | difference | predicted | found |
|---|---|---|---|---|---|
| sRGB | 76.39° | 74.48° | -1.91° | jump | jump |
| P3 | 76.39° | 79.66° | +3.27° | none | none |
| Rec. 2020 | 89.68° | 87.03° | -2.65° | jump | jump |

That is why P3 differs. Its blue has sRGB's place in the diagram, and so the same hue
line, but its *green* is further to the left, so the side turns away from the line. Keep
sRGB's red and blue and move only its green, from x = 0.300 to 0.281: there the side
touches the line, and further left the jump is gone. Rec. 2020 has another blue, near the
limit of what an eye can see. Its hue line rises almost straight up, and its side lies
just to the right of it. The edge is back.

The test speaks for the first step away from blue. A wall could still fold further on, or
at another color, so the script also looks at 6400 colors on each of the six walls: in the
three gamuts it finds no fold in Oklab but the one at blue. In a space where dimming does
shift the hue, the line has to be taken at constant lightness. With that, the sign of the
difference tells jump from no jump in all 21 cases tried: seven spaces, three gamuts.

## Is the other side "truly" stronger?

By every formula tried, yes. Take the two colors on either side of the first exit's jump,
0.02 degrees of hue apart, `#0027ef` and `#0300ff`. The second has more chroma in all
seven spaces, by 5 to 14 %. And the two are not nearly the same color:

- 0.030 apart in Oklab, where CSS Color 4 takes 0.02 as just noticeable;
- 3.2 apart by CIEDE2000, the industry's formula for color differences. A typical degree of
  hue in the same row is 0.45, and the degree with the jump in it 7.0;
- 2.3 apart in CAM16-UCS and 0.014 in JzAzBz, two newer spaces.

What is odd is only that the two stand side by side. The path between them through the
gamut is smooth, but it runs in a direction that the picker's hue axis cannot show.

## Blue is alone, and yellow is the nearest

In Oklab, yellow is steep on *both* sides: 18 and 20 % of its chroma per degree in sRGB, and
up to 35 % in Rec. 2020. But it has no jump, and yellow is a mix of two lights: below its own
lightness it is no longer a corner, so its peak is one point and not a line down to black.
Red, green, cyan and magenta change by at most 8 % per degree. None of them leans, in any of
the three gamuts.

## Is this what you get when you just have "OK"?

The person who saw the edge asked this next, and the plain answer is no. More complex
spaces have the edge too, and IPT, a space made for even hues, has it worst.

In 1995 Hung and Berns asked people to match paler blues to a strong one until the hue
looked the same. The white dots in the x, y diagram above are their results, all of one
luminance. The strong blue, another screen's, is just inside sRGB's side. The dots at
three quarters and at half strength lie on it, or within 0.005 of it, where the lines of
CAM16-UCS and CIELAB have long gone inwards. Only the palest dot is clearly inside. This
takes no model of hue, only a conversion from their white to the screen's, and three
common ways to do that all keep the two dots that close. **The people in that experiment,
not Oklab, put the line of one blue close along sRGB's wall.**

| Space | chroma left 1° before blue: sRGB | P3 | Rec. 2020 | jump in | spread of one blue: paler | lighter and darker |
|---|---|---|---|---|---|---|
| IPT | 58 % | 74 % | 61 % | all three | 3.0° | 7.5° |
| JzAzBz | 83 % | 93 % | 96 % | none | 3.2° | 7.6° |
| ICtCp | 73 % | 88 % | 87 % | sRGB | 3.3° | 7.6° |
| Oklab | 73 % | 90 % | 78 % | sRGB, Rec. 2020 | 5.6° | 11.6° |
| CIELUV | 92 % | 94 % | 95 % | none | 7.3° | 13.6° |
| CAM16-UCS | 98 % | 98 % | 99 % | none | 10.7° | 18.0° |
| CIELAB | 94 % | 94 % | 95 % | none | 13.7° | 22.3° |

The last two columns are the standard deviation of the hue angle over blues that the
observers called one hue, which an ideal space would give one angle: the four of the
figure, then eight from their second experiment, from dark to nearly white. The four
spaces with the smallest spread are the four that drop most in sRGB. In the wider gamuts
the link is loose: in Rec. 2020 JzAzBz has hardly an edge. A degree is not the same step
in every space, so read the order and not the decimals. And the four are not independent
witnesses: JzAzBz was made with these very observers as its reference, by its author's
slides, and Oklab was fitted to the hue data behind IPT.

Later experiments with new observers agree about blue. Zhao and Luo (2020) found IPT and
JzAzBz better than CIELAB and CAM16-UCS, "especially in the blue region". Wang, Wei and Qu
(2022) compared nine spaces, Oklab not among them, on colors up to Rec. 2020: ICtCp kept
its hues straightest, and CIELAB "had the worst performance, especially in the blue hues".

**What CIELAB pays** is well known: take chroma from its blue at a constant hue and, as
CSS Color 4 puts it, "it becomes noticeably purple". CIELUV's does the same, more mildly:
its tints move from hue 264 to 285 as Oklab counts, CIELAB's to 303.

![sRGB blue lightened at one hue in Oklab, JzAzBz, CAM16-UCS and CIELAB](blue-edge-in-oklch/tints.svg)

**CAM16-UCS** is the most complex of these, and it has no jump. But its blue tints lean to
lavender. The observers' palest blue of one luminance is at 258 degrees in it, and the
strong one at 281; in Oklab the pair is at 257 and 266, a drift of the same kind but
smaller. It also needs to know the room: how bright, and what surrounds the screen. A dim
or a brighter room changed the spreads above by less than 0.5 degrees.

**JzAzBz** is the best compromise here: good hue, and no jump. But in sRGB it only just
misses one (0.7 degrees), so right at blue its slope is 75 % of the chroma per degree. It
softens the edge and does not remove it. It also works with absolute light, so one must
say how bright white is. The numbers here are for 203 cd/m², video's reference white. At
48 its slope is 32 %, at 400 it is 231 %, and at 1000 it jumps too, by a hair. ICtCp works
with absolute light as well, and jumps in sRGB at each of these.

### The crease is another matter

The CIELAB part of the first figure has no jump, and one still sees a dark line at blue.
That is a *crease*: the chroma climbs to blue on one side and falls on the other (6.8 and
5.5 % per degree; in CAM16-UCS 2.5 and 0.4), so two smooth walls meet at an angle there.
Every primary has such a line; look at red in the first figure. The crease comes from the
screen's lights, and none of these spaces smooths it away. The jump belongs to the space
and the gamut together. Blue is by far the darkest of the primaries, which may be why its
crease shows as a dark line.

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
- **Fill a box**, as Ottosson's Okhsl does: saturation counts from grey up to the largest
  chroma of each hue and lightness. That hides empty places and evens out the middle, but
  full saturation is still the gamut's wall, edge and all. Its author says as much: at 100
  % "the variation in perceived chroma is larger, due to the shape of the sRGB gamut".

The OKLCH picker by Evil Martians shows the limit as it is: it leaves holes where the
screen has no color, and its authors explain that each hue has its own maximum.

**For vtr:** the picker of [the theme studio](../plan/phase-12o-theme-studio.md) stays in
Oklab. It starts from `max_chroma` in `vtr/color/gamut_edge.hpp`, which returns the first
exit. From there it goes on while the nearest color of the screen cannot be told from the
one wanted, which carries it over the sliver to pure blue. Then it smooths the limit near
blue.

## Earlier work

The pieces were known, blue's among them:

- **Ottosson, "A perceptual color space for image processing"** (2020), read. While he fitted
  Oklab, "the blue colors folded in on themselves slightly, resulting in a non-convex sRGB
  gamut", and he added a constraint against it. We read this as the reason why sRGB's blue
  sits so near the limit. A fold of 0.16 degrees is left.
- **Ottosson, "sRGB gamut clipping"** (2021), read. His code warns of "some blue hues
  where the dS/dh is close to infinite" (S is chroma over lightness), and the text names
  "sharp ridges of high chroma" and suggests a smoothed gamut.
- **Ottosson, "Okhsv and Okhsl"** (2021), read: saturation in HSLuv "does not vary smoothly
  due to the uneven shape of the sRGB gamut".
- **CSS Color 4**, sections 9 and 14, read in part: CIELAB's purple, and gamut mapping that
  allows for concave surfaces. **CSS working group issue 7071** (2022), read in part: "the
  transition to blue has a very sharp transition" when mapping in Oklch.
- **Two open-source pickers**, `color-tools` and `color-taylor` (2026), their notes read:
  both found that the ray through sRGB's blue leaves at 0.266 and comes back at 0.313, and
  the second that a search which stops at the first exit misses blue.

We found no earlier account that compares gamuts, gives the condition on the side to green, or
sets the edge beside the observers' data. That was a handful of web searches in English, not
a survey of the literature.

## Proven, measured, guessed

- **Proven** from the formulas: all pure blues share one Oklab hue; the condition above,
  for the wall's first step from blue, in spaces built like Oklab (matrix, power, matrix).
- **Measured** by the script: every table; that there is a jump in sRGB and Rec. 2020 and
  none in P3; that Oklab has no second fold there; the 21 cases.
- **Measured by others:** the blues of 1995. They had another screen and another white
  (illuminant C), and there are steps of a quarter between the four. They show that the
  line runs *near* the wall, not on which side of it: whether an ideal space would have a
  jump or only a steep hill is open.
- **Guessed:** that good hue and the edge go together beyond these seven spaces, or beyond
  sRGB; the reason for the crease's darkness.

## Sources

Read: [Oklab](https://bottosson.github.io/posts/oklab/), [gamut
clipping](https://bottosson.github.io/posts/gamutclipping/) and [Okhsv and
Okhsl](https://bottosson.github.io/posts/colorpicker/) (Ottosson); [CSS Color
4](https://www.w3.org/TR/css-color-4/), for its matrices and the quotations; [issue
7071](https://github.com/w3c/csswg-drafts/issues/7071), three of its messages;
[BT.2020-2](https://www.itu.int/rec/R-REC-BT.2020) and [SMPTE ST
2113](https://pub.smpte.org/pub/st2113/st2113-2018.pdf), for the primaries; Hung and
Berns' tables ([Zenodo 3367463](https://zenodo.org/records/3367463)); Wang, Wei and Qu,
"Constant hue loci in different color spaces for stimuli in Rec. 2020 color gamut and HDR
conditions", [Optics Express 30(25), 44896
(2022)](https://ira.lib.polyu.edu.hk/bitstream/10397/105929/1/oe-30-25-44896.pdf), in
part; [Safdar's slides on JzAzBz](https://color.org/events/prague/MuhammadSafdar2017.pdf)
(2017), for the data it was made with; [Evil Martians on
OKLCH](https://evilmartians.com/chronicles/oklch-in-css-why-quit-rgb-hsl);
[color-tools](https://github.com/lehotskysamuel/color-tools) and [color-taylor, pull
request 147](https://github.com/redlamp/color-taylor/pull/147).

Read as an abstract only: Zhao and Luo, "Hue linearity of color spaces for wide color
gamut and high dynamic range media", [JOSA A 37(5), 865
(2020)](https://doi.org/10.1364/JOSAA.386515); Hung and Berns, "Determination of constant
hue loci for a CRT gamut and their predictions using color appearance spaces", Color
Research and Application 20(5), 285 (1995).

Only found: the papers of IPT (Ebner and Fairchild, 1998), JzAzBz (Safdar et al., 2017)
and CAM16 (Li et al., 2017), BT.2100 for ICtCp, BT.2408 for the reference white, and IEC
61966-2-1 for sRGB. The constants of IPT, JzAzBz, CAM16 and ICtCp were compared with the
source of the `colour` library, and its test values come out here.
