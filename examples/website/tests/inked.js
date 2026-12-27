// What the tests of the pages see of a picture whose curves curve_ink.js draws. How the pixels are
// mixed is in ink_test.cpp; here it is that the canvas has the SVG's curves, where and as they are.

const shown = (at) => at.checkVisibility({ visibilityProperty: true });

// Who draws the curves of the SVG: "canvas", "SVG", or what is wrong.
export function drawer(svg) {
  const inks = [...svg.parentElement.querySelectorAll("canvas.ink")].filter(shown), curves = shown(svg.querySelector(".curved > *"));
  return inks.length > 1 ? "two canvases" : inks.length && curves ? "both" : inks.length ? "canvas" : curves ? "SVG" : "nobody";
}

// The canvas's pixels, once: at(x, y) gives [red, green, blue, opacity] at a place of the SVG.
export function pixels(svg) {
  const canvas = svg.parentElement.querySelector("canvas.ink"), { width, height } = canvas;
  const page = svg.ownerDocument.defaultView, { data } = canvas.getContext("2d").getImageData(0, 0, width, height, { colorSpace: "srgb" });
  const box = svg.getBoundingClientRect(), scale = page.devicePixelRatio;
  return {
    data, at: (x, y) => {
      const i = 4 * (Math.floor(y * scale) * width + Math.floor(x * scale));
      return [...data.slice(i, i + 4)];
    },
    sized: Math.abs(width - box.width * scale) <= 1 && Math.abs(height - box.height * scale) <= 1,
  };
}

// The SVG gets the curves as they are, as for paper: while the canvas has them it is not given them.
export function written(svg) {
  const page = svg.ownerDocument.defaultView;
  page.dispatchEvent(new page.Event("beforeprint"));
}

// Whether the canvas has the thick line `path`, whole, in its color, and nothing of it beside it.
export function has(svg, path) {
  written(svg);
  const { at, sized } = pixels(svg), look = svg.ownerDocument.defaultView.getComputedStyle(path), half = parseFloat(look.strokeWidth) / 2;
  if (!sized) return "the canvas has another size";
  const color = look.stroke.match(/\d+/g).slice(0, 3).map(Number), long = path.getTotalLength(), wrong = [];
  const same = (one) => one[3] === 255 && color.every((value, i) => Math.abs(value - one[i]) <= 2);
  for (let part = 0.02; part < 0.98; part += 0.01) {
    const { x, y } = path.getPointAtLength(part * long), next = path.getPointAtLength(part * long + 0.5);
    const size = Math.hypot(next.x - x, next.y - y), across = [(y - next.y) / size, (next.x - x) / size];
    // A place is this near to the edge when its pixel's far corner is within the line.
    for (const [by, inside] of [[0, true], [half - 1.45, true], [1.45 - half, true], [half + 1.5, false], [-half - 1.5, false]])
      if (same(at(x + by * across[0], y + by * across[1])) !== inside) wrong.push(`${inside ? "not" : "also"} ${by} beside ${x.toFixed(0)} ${y.toFixed(0)}`);
  }
  return wrong.length ? `${wrong.length} places wrong: ${wrong.slice(0, 3)}` : "true";
}
