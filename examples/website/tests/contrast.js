// What the site's page tests share about colors: WCAG 2.2, 1.4.3 and 1.4.11.
const channel = (v) => (v /= 255) <= 0.04045 ? v / 12.92 : ((v + 0.055) / 1.055) ** 2.4;

// The numbers of a computed color.
export const numbers = (color) => color.match(/[\d.]+/g).map(Number);
const luminance = ([r, g, b]) => 0.2126 * channel(r) + 0.7152 * channel(g) + 0.0722 * channel(b);

// The contrast of two colors as `numbers` gives them, from 1 to 21.
export function contrast(one, other) {
  const [a, b] = [luminance(one), luminance(other)];
  return (Math.max(a, b) + 0.05) / (Math.min(a, b) + 0.05);
}

// The color that is under `at`, its own included.
export function under(at) {
  for (; at; at = at.parentElement) {
    const color = numbers(at.ownerDocument.defaultView.getComputedStyle(at).backgroundColor);
    if (color.length === 3 || color[3] === 1) return color;
  }
  throw new Error("nothing is under a text");
}

// The texts seen in the window `page`: how many, and those too faint on what is under them.
export function texts(page) {
  let count = 0;
  const faint = [];
  for (const each of page.document.querySelectorAll("body *")) {
    if (each.closest("svg, .skip") || !each.checkVisibility()) continue;
    if (![...each.childNodes].some((node) => node.nodeType === 3 && node.data.trim())) continue;
    count += 1;
    if (contrast(numbers(page.getComputedStyle(each).color), under(each)) < 4.5) faint.push(each.id || each.className || each.tagName);
  }
  return { count, faint };
}

// Whether the ring of the element that has the focus is seen: by 3 to 1 on what is around it,
// and inside of the window.
export function ringed(on) {
  const page = on.ownerDocument.defaultView, look = page.getComputedStyle(on), box = on.getBoundingClientRect();
  return look.outlineStyle !== "none" && box.top >= 0 && box.bottom <= page.innerHeight + 1
    && contrast(numbers(look.outlineColor), under(on.parentElement)) >= 3;
}

// The two forms of the site's colors as the text of a style attribute, whatever this system prefers.
export async function looks() {
  const sheet = await (await fetch("/vtr/colors.css")).text();
  return { light: sheet.match(/^:root\{(.*?)\}/)[1], dark: sheet.match(/dark\)\{:root\{(.*?)\}/)[1] };
}
