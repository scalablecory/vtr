// Words of a page that a person cannot read: "/_test/words.js", for words.py, which looks at every
// page of a site, and for a page test, which can look in each state that it brings about.
import { isSeen, reached } from "./page.js";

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

// Pixels: a control's height (WCAG 2.2, 2.5.8) and the size of the type.
const least_finger = 24, least_type = 12;

// What is too large or too small on the window `page` as it is now, a text for each:
//   wider than the window  the page can be scrolled sideways: by how much, and what reaches farthest;
//   low for a finger       a control that is not pressed 12 pixels over or under its middle. Its
//                          room may be larger than what is drawn. A link within a sentence is as
//                          high as its line and is not told;
//   small type             words of less than 12 pixels, as they are drawn in a picture's scale.
// What lies in an element with data-kept="low", or "small-type", is so on purpose: its text begins
// with "kept, ".
export function sizes(page) {
  const doc = page.document, faults = [], alike = new Map(), top = doc.documentElement, by = top.scrollWidth - top.clientWidth;
  const add = (what, at, words) => { // those of one kind in one place become one line, with the words of the first
    const kind = `${what}: ${at.id ? "" : `${about(at.parentElement)} `}${about(at)}`, one = alike.get(kind);
    if (one) ++one.more; else alike.set(kind, { said: text({ data: words }), more: 0 });
  };
  const kept = (at, what) => at.closest(`[data-kept~="${what}"]`) ? "kept, " : "";
  if (by > near) {
    const right = (each) => each.getBoundingClientRect().right;
    const far = [...doc.body.querySelectorAll("*")].filter(isSeen).reduce((a, b) => right(b) > right(a) ? b : a, doc.body);
    faults.push(`wider than the window by ${by}: ${about(far)}`);
  }
  const from = [page.scrollX, page.scrollY];
  for (const each of doc.querySelectorAll("a[href], button, input, select, textarea, summary, [role=button], [tabindex='0']")) {
    if (!isSeen(each) || each.disabled || each.type === "hidden" || each.closest("[inert]")) continue;
    const box = each.getBoundingClientRect(), beside = [...each.parentElement.childNodes].some((one) => one.nodeType === 3 && one.data.trim());
    if (box.width <= 2 || box.height <= 2 || (each.localName === "a" && beside && page.getComputedStyle(each).display === "inline")) continue;
    // A label takes the finger for its field.
    const all = [each, ...each.labels ?? []].filter((one) => one.getBoundingClientRect().height > 2);
    if (all.some((one) => one.getBoundingClientRect().height >= least_finger - 0.5)) continue;
    each.scrollIntoView({ block: "center", behavior: "instant" });
    if (!all.some((one) => reached(one, (least_finger - 1) / 2))) add(`${kept(each, "low")}low for a finger, ${Math.round(box.height)}`, each, each.textContent);
  }
  page.scrollTo({ left: from[0], top: from[1], behavior: "instant" });
  const walk = doc.createTreeWalker(doc.body, 4);
  for (let node; (node = walk.nextNode());) {
    const at = node.parentElement;
    if (!node.data.trim() || at.closest("script, style, noscript, template") || !isSeen(at) || !around(page, at)) continue;
    const drawing = at.closest("svg") && at.getScreenCTM?.(), scale = drawing ? Math.hypot(drawing.b, drawing.d) : 1;
    const high = parseFloat(page.getComputedStyle(at).fontSize) * scale;
    if (high < least_type - 0.05) add(`${kept(at, "small-type")}small type, ${high.toFixed(1)}`, at, node.data);
  }
  for (const [what, { said, more }] of alike) faults.push(what.replace(": ", `: ${said}${more ? ` and ${more} more` : ""} in `));
  return faults;
}

// For a page test, which calls `look(page)` after each thing that changes the page (in what waits
// for the page to be drawn, say) and reports `told()` at its end: the faults of all these states,
// each once with the width at which it came first, or "none".
export function reader() {
  const faults = new Map();
  let most = 0;
  return {
    look(page) {
      const found = words(page);
      most = Math.max(most, found.looked);
      for (const each of found) if (!faults.has(each)) faults.set(each, `${page.innerWidth}: ${each}`);
    },
    told: () => [...faults.values()].join("; ") || (most ? "none" : "no words were looked at"),
  };
}
