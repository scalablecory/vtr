// Words of a page that a person cannot read: "/_test/words.js", for words.py, which looks at every
// page of a site, and for a page test, which can look in each state that it brings about.

const near = 1; // pixels beside each other that are no fault
const text = (node) => `"${node.data.trim().replace(/\s+/g, " ").slice(0, 40)}"`;
const about = (at) => at.id ? `#${at.id}` : at.localName + [...at.classList].slice(0, 1).map((each) => `.${each}`).join("");
const both = (a, b) => ({ left: Math.max(a.left, b.left), right: Math.min(a.right, b.right), top: Math.max(a.top, b.top), bottom: Math.min(a.bottom, b.bottom) });
const none = (box) => box.right - box.left < 0.5 || box.bottom - box.top < 0.5;
const hides = (over) => over === "hidden" || over === "clip";
const drawn = (color) => !/^(transparent|.*[,/] ?0\))$/.test(color);

// What is around a text in the window `page`: `cuts`, the boxes that hide what is beyond them;
// `shows`, those that show a part of it, which can be scrolled too; `frame`, the nearest that a
// person sees by its border or its color; and `layer`, what lies over the page as a whole, or null.
// Null for a text that is hidden on purpose, as for a screen reader.
function around(page, from) {
  const cuts = [], shows = [];
  let frame = null, layer = null, free = "", wide = true, high = true;
  for (let at = from; at && at !== page.document.documentElement; at = at.parentElement) {
    const look = page.getComputedStyle(at), box = at.getBoundingClientRect();
    const opaque = drawn(look.backgroundColor);
    if (look.clip !== "auto" || /^inset\((50|100)%/.test(look.clipPath)) return null;
    // What is placed from a farther box is not cut by the ones between.
    const counts = !free || (free === "absolute" && look.position !== "static");
    if (counts) free = "";
    if (at === page.document.body) break;
    if (!frame && counts && wide && (opaque || parseFloat(look.borderLeftWidth) + parseFloat(look.borderRightWidth) > 0)) frame = at;
    const rolls = (over) => over === "auto" || over === "scroll";
    if (counts && (look.display !== "inline" || at.localName === "svg")) {
      const across = look.overflowX, down = look.overflowY;
      if ((hides(across) && box.width <= 2) || (hides(down) && box.height <= 2)) return null;
      const room = { left: -Infinity, right: Infinity, top: -Infinity, bottom: Infinity };
      if (across !== "visible") Object.assign(room, { left: box.left, right: box.right });
      if (down !== "visible") Object.assign(room, { top: box.top, bottom: box.bottom });
      shows.push(room);
      // Beyond a box that can be scrolled nothing is lost, whatever is around it. "..." is meant.
      if (rolls(across)) wide = false;
      if (rolls(down)) high = false;
      const meant = look.textOverflow === "ellipsis" || look.webkitLineClamp !== "none";
      cuts.push({
        at, box: {
          ...room, ...wide && !meant ? {} : { left: -Infinity, right: Infinity },
          ...high && look.webkitLineClamp === "none" ? {} : { top: -Infinity, bottom: Infinity },
        },
      });
    }
    if (look.position === "absolute" || look.position === "fixed") free = look.position;
    if (!layer && (look.position === "fixed" || look.position === "sticky" || (look.position === "absolute" && opaque) || at.matches("dialog, [popover]"))) layer = at;
  }
  return { cuts, shows, frame, layer, wide: wide && free !== "fixed" };
}

// The faults of the words that the window `page` shows as it is now, a text for each, and as
// `looked` how many texts there were:
//   cut off            a box or a picture hides a part of them;
//   beyond the window  they go past its right side, or its left;
//   beyond their box   they stick out of one with a border or a color of its own, sideways;
//   on each other      two texts lie in one place.
// Not told: words that no part is seen of, those that "..." ends, what can be scrolled to, and what
// lies under a layer of its own (a dialog, a fixed bar).
export function words(page) {
  const doc = page.document, faults = new Set(), lines = [], wide = doc.documentElement.clientWidth;
  // Whether the window can be scrolled sideways, to words that are all beyond it.
  const scrolls = doc.documentElement.scrollWidth > wide + near && ![doc.documentElement, doc.body].some((each) => hides(page.getComputedStyle(each).overflowX));
  const range = doc.createRange(), walk = doc.createTreeWalker(doc.body, 4); // the texts
  let looked = 0;
  for (let node; (node = walk.nextNode());) {
    const at = node.parentElement;
    if (!node.data.trim() || at.closest("script, style, noscript, template, select, textarea")) continue;
    if (!at.checkVisibility({ opacityProperty: true, visibilityProperty: true })) continue;
    range.selectNodeContents(node);
    const rows = [...range.getClientRects()].filter((row) => row.width > 0.5 && row.height > 0.5);
    const there = rows.length ? around(page, at) : null;
    if (!there) continue;
    looked += 1;
    const seen = rows.map((row) => there.shows.reduce(both, row)).filter((row) => !none(row));
    if (!seen.length) continue;
    for (const { at: by, box } of there.cuts) {
      // A letter's box is higher than the letter.
      const lost = (row) => row.left < box.left - near || row.right > box.right + near || row.top < box.top - row.height / 4 || row.bottom > box.bottom + row.height / 4;
      if (rows.some(lost)) faults.add(`cut off: ${text(node)} by ${about(by)}`);
    }
    if (there.wide && seen.some((row) => (row.right > wide + near && (row.left < wide || scrolls)) || (row.left < -near && row.right > 0))) faults.add(`beyond the window: ${text(node)} in ${about(at)}`);
    if (there.frame) {
      const box = there.frame.getBoundingClientRect();
      if (seen.some((row) => row.left < box.left - near || row.right > box.right + near)) faults.add(`beyond their box: ${text(node)} in ${about(there.frame)}`);
    }
    for (const row of seen) lines.push({ node, row, layer: there.layer });
  }
  lines.sort((a, b) => a.row.top - b.row.top);
  lines.forEach((one, i) => {
    for (let k = i + 1; k < lines.length && lines[k].row.top < one.row.bottom; ++k) {
      const other = lines[k], shared = both(one.row, other.row);
      if (one.node === other.node || one.layer !== other.layer) continue;
      // Lines close to each other share the room above and below their letters.
      const least = Math.min(one.row.bottom - one.row.top, other.row.bottom - other.row.top);
      if (shared.right - shared.left > 2 && shared.bottom - shared.top > 0.3 * least) faults.add(`on each other: ${text(one.node)} and ${text(other.node)}`);
    }
  });
  return Object.assign([...faults], { looked });
}
