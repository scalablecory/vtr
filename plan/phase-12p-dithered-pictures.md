# Phase 12p: Dithered pictures

*Milestone numbers below are the ones before 2026-12-28:
[old and new](done/README.md#the-milestones-old-numbers).*

Added on 2026-12-24 at the owner's request, for research and a plan only ("I don't want
you to start making this"):

> I want to add an error-diffusion dithering library to the project. I want it to use the
> best error diffusion patterns. The source might be in a different colorspace than the
> target. The error accumulation and blending calculations should use correct math for
> this. I imagine an OKLCH color getting mapped to an 8-bit sRGB color, the quantization
> difference being collected and accumulated in a way that is correct. This area might need
> some research, but i think linear light error collector makes sense?
>
> Additionally, I want a library that will take a set of colors, potentially a large one
> like for an actual image, and derive an optimized color pallete that would provide the
> most bang for buck in a dithered image. I remember an old app used to have something
> called "optimized octree" and i imagine there are better algorithms today.
>
> Combined I would be able to convert a 64-bit XYZ image into an 8-bit pallete image.

Claude's reading:
- Two components in `libraries/media/`: `dither` and `palette`. Both use `color`; neither
  uses the other, so each is usable alone. What joins them is a list of colors.
- "64-bit XYZ" is four channels of 16 bits (X, Y, Z and one unused). XYZ in `float` and
  `double` is taken too.
- "8-bit palette image" is at most 256 colors of 8-bit sRGB and one index byte per pixel.
- Placed in M18, where work goes that no milestone names. The alternative is M5c, beside
  the theme studio, the other showcase of `color`.

**Reached when** a 16-bit XYZ picture becomes a 256-color picture in a few lines of a
caller's code, the result scores at least as well as the best tool in item 2's comparison
at 16, 64 and 256 colors, and the owner has looked at the pictures.

## What the research says

### Linear light for the error: yes

The eye blends neighboring dots by adding their light, so the average that dithering must
keep is an average of light. Half black and half white dots look like linear 0.5, which is
sRGB code 188 and not 128. Diffusing sRGB's code values makes a picture too bright [1];
diffusing Oklab or OKLCH values is wrong in the same way, and a hue angle cannot be
averaged at all.

- The error is `wanted light - light of the color as stored`: the 8-bit code is decoded
  again, so that its rounding is part of the error.
- Which linear space holds the error does not matter. XYZ, linear sRGB and linear Rec.
  2020 differ by a matrix, and the weights are plain numbers, so the carried error is the
  same color in each. Linear light of the target's primaries is the natural choice,
  because the target's limits are simple there.
- So an OKLCH pixel is converted to linear light first, and nothing after that is OKLCH.
- For 8 bits per channel the neighboring codes are so close that linear and encoded
  arithmetic give nearly the same picture. It matters for palettes and for formats such as
  5:6:5.

### Choosing the nearest color is a separate question

Common advice is to diffuse in linear light and to pick the nearest palette color in a
perceptual space such as Oklab. There is a catch:

- With the nearest color measured by plain distance in the space that holds the error, the
  error is proved to stay bounded, provided that every input color lies inside the convex
  hull of the palette (the solid that the palette's colors span) [2].
- Claude's inference: the proof carries over to any fixed matrix applied to linear light,
  since a hull stays a hull. It does not cover Oklab distance, whose cube root bends the
  space.
- A linear space made to line up with CIELAB exists for this purpose (Yycxcz) [3], and
  allows brightness errors to weigh more than hue errors.

Item 1 measures the three: linear distance, a Yycxcz-like weighted distance, and Oklab.

### Colors that the palette cannot reach

Outside the hull the error never cancels. It grows and smears across the picture. This is
common: one project found 62% of pixels outside the hull of a 16-color k-means palette
[4]. Three remedies, which add up: a palette that spans more (below), moving an
unreachable color to the hull before diffusing, and a limit on the carried error. The
limit is always there; it gives up some light, so it is counted and the caller can read
the count.

### Patterns

| Pattern | For | Verdict |
|---|---|---|
| Floyd-Steinberg, every other row reversed | anything | The baseline. Worms in light and dark areas, patches of regular texture near 1/2, 1/3 and 1/4 [5] |
| Ostromoukhov 2001: three neighbors, weights by level | separate channels | Fixes most of that and does less arithmetic per pixel [5] |
| Zhou and Fang 2003: the same, plus a modulated threshold | separate channels | Claims no artifacts at any level [6]. Only its abstract was read. The first choice to beat |
| Jarvis-Judice-Ninke, Stucki, Sierra: 10 to 12 neighbors | anything | Slower and coarser [7]; compared, and kept only if one wins |
| Atkinson | a look | Drops a quarter of the error, so the average is wrong. Not offered |

The two level-dependent patterns are tuned for one channel between two levels. That fits
8-bit sRGB or 5:6:5 exactly: a value lies some fraction of the way, in light, between two
codes, and the fraction picks the weights. A free palette has no such fraction ready
made, so published work uses fixed patterns there, and **"best" has two answers, one per
kind of target**, unless the next section's idea joins them.

### Patterns that adapt to contrast

The owner (2026-12-24): "brightness-adapted patterns sound interesting. i wonder if that
could be further generalized in a way that makes it better -- contrast-adapted. vtr has
some color comparison algorithms in it already."

Claude's reading: there are two contrasts, and both are worth trying.

- **Between the dots.** A pixel of a free palette lies between a few palette colors. Take
  the two that it mostly mixes: how far it lies from one to the other, in light, is the
  fraction that a free palette seemed to lack, so the level-dependent weights apply again.
  How different the two look says how visible the dots are. One 8-bit code step cannot be
  seen; black on white can. So the contrast decides which colors may be mixed, and how
  strongly the threshold is modulated against worms. The search found no one doing this
  for a free palette. The nearest relative is for printers: of the inks that can make a
  color, use the four whose brightness differs least [10].
- **Within the picture.** Busy texture hides dots, and a clear sky shows them. Published:
  weights and threshold looked up by the local contrast, frequency and direction of the
  picture, which keeps fine detail [11] (abstract only).

What to watch:
- For two given colors, more contrast makes the same dots easier to see but does not
  change which arrangement is best. So the weights probably follow the fraction, and
  contrast the choice of colors and the modulation.
- `color`'s differences (Delta E 2000, Oklab) were made for large patches. In fine dots the
  eye sees brightness much better than hue, so brightness has to weigh more. `contrast`
  (WCAG) sees brightness only, and was made for text.
- The average light stays right whatever adapts, as long as the weights add up to 1.
- Differences between palette colors are computed once per palette: 32,640 pairs at 256
  colors. The contrast within the picture costs work for every pixel.

### The palette

"Optimized octree" was probably Paint Shop Pro's name (from memory, not checked). An
octree is quick, and long surpassed:

- k-means started from a good splitting method is the standard answer. It lowers the
  squared error of the methods that split or merge groups of colors, which median cut and
  the octree are, by 18 to 50% on average [8].
- All of these minimize the distance to the nearest single color, which is the wrong goal
  for a dithered picture. Dithering shows mixtures, so a palette should put its colors
  where their mixtures cover the picture, without mixing colors so different that the dots
  show.
- `ditherfit` [4] fits exactly that. At 16 colors it reports a visible error of 4.02,
  against 5.54 for k-means, 6.31 for an octree and 8.80 for median cut; its 16 colors beat
  32 from k-means. If nothing is dithered it is the worse palette (6.24 against 4.99).
- That is one unreviewed project, on four small pictures, with nothing reported above 32
  colors. **The gain at 256 colors is unknown**, and probably smaller. Item 1 finds out.
- Improving on it: mixtures are straight lines only in linear light, but errors should be
  weighed as the eye does. `ditherfit` approximates that by brightness alone and says so.
  The full form is a 3 by 3 weight per color, the slope of Oklab at that color.
- Fitting palette and dots together (Huang and others, 2015 [7]) suppresses noise well but
  takes 11.6 s for 512 by 512 pixels at 256 colors, and is not error diffusion. Left out.

### Judging the result

Pixel by pixel, dithering always looks worse than not dithering. The comparison has to
blur both pictures as the eye does and then measure the color difference (S-CIELAB is the
known form [3, 8]). A method wins easily under the measure it was fitted to [9], so the
fit uses Oklab and the score uses CIELAB, with the owner's eyes as the last word.

## Target use

A sketch: item 3 settles the names against real callers.

```cpp
// Any color space to 8-bit sRGB, row by row.
dither::to_format<color::r8g8b8, color::srgb> out{width};
out.row(oklch_pixels, bytes);

// A 16-bit XYZ picture to 256 colors: the picture is read twice.
palette::builder colors;
for (auto row : picture) colors.add(row);
auto best = colors.fit(256);              // 8-bit sRGB colors, made to be dithered

dither::to_palette out2{best, width};
for (auto row : picture) out2.row(row, indexes);
```

## Items

- [ ] 1. The experiment, thrown away afterwards; its numbers go into item 3's record. Real
  photographs (Kodak and CQ100, downloaded and not committed), and made pictures: slow
  gradients, saturated patches, flat areas with text.
  - [ ] Read what the research did not reach: Zhou and Fang's full paper, structure-aware
    error diffusion, matrix-weighted diffusion (Damera-Venkata), and whether any pattern
    considered is under a patent still in force.
  - [ ] For separate channels: the patterns above, at 8 bits, 5:6:5 and 1 bit. Channels
    dithered alone against dithered together, which should show less brightness noise.
  - [ ] For a palette: three distances by the patterns, at 16, 64 and 256 colors.
  - [ ] Patterns that adapt to contrast, each part alone and then together: weights by the
    fraction between two palette colors, the choice of colors and the modulation by the
    difference between them, and both by the picture's local contrast. The difference as
    Oklab's, as Delta E 2000, and with brightness weighing more. A part that does not beat
    the best fixed pattern is dropped.
  - [ ] Unreachable colors: moved to the hull, a limited error, and both.
  - [ ] The palette fitted for mixtures against k-means, at 16, 64 and 256 colors. If it
    does not win at 256, k-means is the default there.
- [ ] 2. The score, as a test tool that both libraries use: the blurred color difference
  (mean and 95th percentile), the drift of the average color, low-frequency noise (worms),
  and the share of pixels outside the hull. Checked on pictures whose score is known. The
  same score for pngquant and Pillow, run as outside programs on the development machine
  (a decision record allows them).
- [ ] 3. The decision record: item 1's numbers, the defaults, the interface of both
  libraries, and who owns the memory. The `anti-monkeys-paw` skill runs on it before
  any library code.
- [ ] 4. `dither` for separate channels: any `color` space in, any packed format of
  `color` out.
  - [ ] Colors outside the target's gamut are mapped by `gamut_map` or clipped, as the
    caller names; another white needs a named adaptation, as in `color`.
  - [ ] Weight tables come from a generator in the tree, not copied from a paper's code.
  - [ ] 16-bit XYZ rows can be read, with the scale named by the caller (`color`'s packed
    formats stop at 32 bits and hold RGB only).
- [ ] 5. `dither` for a palette of 1 to 256 colors, given by the caller or fitted.
  - [ ] The nearest color is found exactly, and faster than by trying all 256.
  - [ ] An option keeps pixels that are already a palette color untouched, for text and
    flat areas beside a photograph.
- [ ] 6. `palette`: colors in, in any number and any order of rows, in bounded memory.
  - [ ] A weighted histogram, a splitting start, then k-means: the palette for pictures
    that are not dithered.
  - [ ] The fit for mixtures: the palette for pictures that are, and the default.
  - [ ] Colors that the caller fixes (black, white, a brand color) stay in it.
  - [ ] The colors are rounded to 8-bit sRGB inside the fit, so that the palette dithered
    with is the palette stored.
- [ ] 7. The two together: an example that turns a 16-bit XYZ picture into an indexed BMP
  file, which needs no compression library. A page of results beside pngquant's for the
  owner to look at.
- [ ] 8. Finish: speed and memory measured with first numbers in the READMEs, usage
  guides, freestanding link, footprint gates, `check.py gate` for both, an adversarial review.

Tests that must exist, beyond the usual gates:
- the average light of a flat area equals the input's, for sources in OKLCH, XYZ and sRGB;
- the same color given in two spaces gives the same picture, but for rounding;
- a picture with no more colors than the palette holds comes back exactly;
- a NaN or infinite pixel spoils only itself, and is counted;
- a color far outside the palette's hull, over a million pixels, does not smear into what
  follows;
- a picture 1 pixel wide, a palette of 1 color, a palette with a color twice, no pixels;
- the same bytes from every compiler, and no random numbers without a seed.

## Notes

### Not in this phase

Ordered and blue-noise dithering; animation (error diffusion flickers between frames);
partial transparency; PNG and GIF writing (`compress` in 12d comes first); more than one
core (each pixel waits for its neighbor); tone mapping of HDR sources, which are clipped
or gamut-mapped as any other.

### Sources

Read in full or in the parts used, unless noted. Figures are the authors' own; nothing was
measured here.

1. Nayuki, [Gamma-aware image dithering](https://nayuki.io/page/gamma-aware-image-dithering).
2. Wu, [slides on error diffusion](https://www.cscamm.umd.edu/programs/ocq05/wu_ocq05.pdf)
   (IBM, 2005), summarizing Adler and others, "The mathematics of halftoning" (2003),
   which was not itself read. The slides warn that the bound can still be large.
3. Kolpatzik and Bouman,
   [Optimized universal color palette design for error diffusion](https://www.imaging.org/common/uploaded%20files/pdfs/Papers/1999/RP-0-93/1761.pdf).
4. [ditherfit](https://github.com/joelvarun/ditherfit), its README only.
5. Ostromoukhov,
   [A simple and efficient error-diffusion algorithm](https://scis.uohyd.ac.in/~chakcs/CIP2018/SIGGRAPH01_varcoeffED.pdf)
   (2001).
6. Zhou and Fang, [abstract](https://history.siggraph.org/?p=115885) (2003).
7. Huang and others,
   [Efficient, edge-aware, combined color quantization and dithering](https://cg.cs.tsinghua.edu.cn/papers/TIP-2015-ColorQuantization.pdf)
   (2015). Its remark on slower and coarser is about Jarvis-Judice-Ninke alone.
8. Celebi,
   [Forty years of color quantization](https://faculty.uca.edu/ecelebi/documents/AIRE_2023.pdf)
   (2023).
9. [Metric divergence in color quantization](https://github.com/Dengyanzhao/color-quantization-metric-divergence),
   its README only.
10. Shaked and others (Hewlett-Packard),
    [US patent 5991438](https://www.freepatentsonline.com/5991438.html), from a search
    summary only.
11. Chang, Alain and Ostromoukhov,
    [Structure-aware error diffusion](https://dl.acm.org/doi/10.1145/1618452.1618508)
    (2009), from a search summary only.
