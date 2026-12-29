# Phase 12o: the detail of its long items

Moved word for word from [the plan](../phase-12o-theme-studio.md).

## The studio page (examples/, an application)

The studio page (`examples/`, an application). It is built in two parts:

What was asked for:
- an OKLCH picker that draws the sRGB and Display P3 gamut edges, from the library;
- seeds, harmony (complementary, analogous, triadic, split-complementary), dark or
  light, and contrast level, all updated live as the user drags;
- the theme shown on real UI (buttons, text, cards, status badges) and on hello-web's
  display (the waterfall and evolving lines);
- each failed check named with its numbers ("text.secondary on surface.raised: 3.9:1,
  needs 4.5:1"), with a one-click fix the library computes;
- colour-vision previews (protan, deutan, tritan) of the whole preview;
- overrides by clicking a role, with the derived roles following and the checks
  rerun;
- output: the C++ snippet using `vtr::theme`, and a CSS custom-property sheet;
- a shareable link that holds the seeds and overrides in the URL (no backend);
- a pasted snippet loaded back (the grammar of its own output only).

The owner, after trying the page (all 2026-12-24):
- "i am on a HDR10 monitor, i feel like the clamping might be assuming an srgb monitor?
  should it detect the monitor used to view the page?"
- of the line in the field that shows where sRGB ends: "i like the outline, don't remove
  it."
- "beyond P3: rec.2020 / rec.2100 should be supported properly, lots of screens can go
  beyond p3 these days. the colorblind selector should change the colorpicker gradients
  too, basically the entire page's colors to be a live preview."

- of the hues around blue, which had been given more width to soften an edge there: "i
  actually don't think i like the stretched hue as a fix. it makes blue have way too
  much representation on the gradient."
- "CSS output should have an option to be put into oklch not RGB, for higher fidelity
  rather than RGB-snapped colors."

The owner (2026-12-25): "update theme studio to have a permanently visible scroll bar.
right now it shows and hides depending on content, and that available width change in
the page moves everything around in a weird way as the content dynamically adds enough
to overflow the page."

The owner (2026-12-26): "Theme Studio doesn't look that great when it's fullscreened for
me. It also doesn't match the rest of the theme on the github pages static app." Of the
first answer to it, the same day: "the 4 column layout is what i don't like, i think. i
want the beautiful gradient to take up more space. also (this is a new ask) we have
triad but it only shows a second color -- we should add a third color so triad shows all
options it finds." Of the second: "theme studio: i like it but it seems like the
neighbor/triad/split should all add a third color? only triad adds the third right now."

Claude's reading of the wish for oklch: the colors are written as derived, before any
rounding to 8 bits, and the checks run on the values as written. Of the one before it:
the theme library supports these colors, and not the page alone; Rec. 2100 includes
light above a page's white. Names, hex values and the snippet keep the true color while
a color-blind view is on. Two choices of the lead's went with it: a limit at Display P3,
and HDR's brightness unused.

From the lead's look at a rough page (2026-12-24), whose first view, a field of colors
to drag and a page that wears the theme, stays:
- a remark stands at what it is about: a small mark at the button in the dark form, in a
  person's words ("This button is hard to see on this panel"), the numbers after it, and
  a button that mends it; the snippet then shows the line that this added;
- overrides come next after the seed: click a color in the form, move it, and the
  `.with(...)` line appears; click the line away again. Then the second color's harmony,
  whose choices are small swatches beside the field;
- the color-blind view is one switch over both forms (since then over the whole page: the
  owner's words above);
- more than one form: a page with text and links, and a chart with `distinct`;
- small: a slider track that the page draws itself, a disabled button that says that it
  is one, and a long line of the snippet that wraps between its calls;
- the address holds the whole recipe, so a link is a theme;
- dragging updates once for each frame, and no frame takes over 16 ms on the machine it
  is measured on (the rough page's update took 3 to 4 ms).
