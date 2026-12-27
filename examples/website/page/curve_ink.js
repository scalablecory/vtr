// The curves of a picture, drawn by vtr (ink/picture.hpp) into a canvas under the picture's SVG: with
// the share of each pixel that a line covers, and mixed with what is under it as light is. A browser
// mixes the numbers of the colors, and with a graphics card has five steps for a pixel's share.
//
// The SVG has an element for each curve, in one of the class `curved`, with their colors, widths,
// dashes and opacity from the style sheet, and Ink reads them there. While the canvas has the curves,
// the SVG has the class `inked`, by which the sheet hides `curved` on a screen, and not on paper. It
// has not when something is missing (the module, a canvas), when the person chose the system's colors,
// and while two fingers enlarge the page: then the browser draws the curves. Ink gives the elements
// their places (`d`) when the browser is to draw them: then, and before printing.
//
//   const ink = await Ink.load(svg, redraw);   redraw() calls show; it is called when the size, the
//                                              screen or the colors changed
//   ink.show({ clip, grid, under, middle, over, stays });   all of it, in the units of the SVG; the
//                                              first `stays` of the middle are drawn anew only when
//                                              their arrays are others
//   ink.move({ one, other, line });            the area and the uppermost line alone, once a frame
import { Module } from "./contour/module.js";

// The smooth curve through the places as the data of an SVG path; that of vtr/raster/curve.hpp, `smooth`.
export function path(points) {
  const last = points.length - 1, say = (x, y) => `${x.toFixed(3)} ${y.toFixed(3)}`;
  const way = (i, axis) => {
    const at = (k) => points[k][axis];
    if (last === 1) return at(1) - at(0);
    if (i === 0) return (4 * at(1) - 3 * at(0) - at(2)) / 2;
    if (i === last) return (3 * at(last) - 4 * at(last - 1) + at(last - 2)) / 2;
    return (at(i + 1) - at(i - 1)) / 2;
  };
  const beside = (i, by) => say(points[i][0] + by * way(i, 0), points[i][1] + by * way(i, 1));
  let out = `M${say(...points[0])}C`;
  for (let i = 1; i <= last; ++i) out += `${beside(i - 1, 1 / 3)} ${beside(i, -1 / 3)} ${say(...points[i])} `;
  return out.trimEnd();
}

const LEAST = 1 / 128; // of a pixel: a place that moved by less is where it was
const wide = matchMedia("(color-gamut: p3)"), chosen = matchMedia("(forced-colors: active)");
const colorSpace = () => {
  const context = document.createElement("canvas").getContext("2d", { colorSpace: "display-p3" });
  return wide.matches && context?.getContextAttributes?.().colorSpace === "display-p3" ? "display-p3" : "srgb";
};

export class Ink {
  #module = null; // null: the browser draws the curves
  #svg;
  #redraw;
  #canvas = null;
  #context = null;
  #sizes = null; // tells the canvas's size in pixels of the screen
  // The last it told, whether the module has it, and what lies lowest in it: { look, places }.
  #size = { width: 0, height: 0, made: false, prepared: null };
  #scale = 1; // pixels of the screen for each unit of the SVG, which is one of the page
  #space = "srgb";
  #probe = null; // a pixel in which the browser makes a color's numbers
  #colors = new Map(); // what the style sheet says, and the numbers for the canvas
  #last = null; // of what `move` draws, the styles and the places as they were drawn
  #picture = null; // what `show` was given, with the places of `move`
  #written = new WeakMap(); // the lines that an element of the SVG has
  on = false; // whether the canvas has the curves

  static async load(svg, redraw) {
    const ink = new Ink();
    ink.#svg = svg;
    ink.#redraw = redraw;
    try {
      ink.#module = await Module.load("curve_ink.wasm");
      ink.#lay();
      ink.#listen();
    } catch (error) {
      ink.#give_up(error);
    }
    return ink;
  }

  show(picture) {
    this.#last = null;
    this.#picture = picture;
    this.#turn(this.#module !== null && !this.#context.isContextLost?.() && !chosen.matches && !(window.visualViewport?.scale > 1.01));
    if (!this.on) return;
    try {
      if (this.#ready()) this.#all(picture);
    } catch (error) {
      this.#give_up(error);
    }
  }

  move({ one, other, line }) {
    const { under, over } = this.#picture;
    this.#picture = { ...this.#picture, under: under && { ...under, one, other }, over: { ...over, line } };
    if (!this.on) this.#write_moving();
    if (!this.on || !this.#last) return;
    try {
      this.#moving(one, other, line);
    } catch (error) {
      this.#give_up(error);
    }
  }

  #give_up(error) {
    console.warn("The browser draws the curves:", error);
    this.#module = null;
    this.#sizes?.disconnect();
    this.#canvas?.remove();
    this.#turn(false);
  }
  #turn(on) {
    this.on = on;
    this.#svg.classList.toggle("inked", on);
    if (this.#canvas) this.#canvas.style.visibility = on ? "" : "hidden"; // it keeps its size
    if (!on) this.#write();
  }

  // The SVG gets the curves as they are now.
  #write() {
    if (!this.#picture) return;
    for (const { of, lines } of this.#picture.middle) {
      const has = this.#written.get(of);
      if (has?.length === lines.length && lines.every((line, i) => line === has[i])) continue;
      of.setAttribute("d", lines.map(path).join(""));
      this.#written.set(of, lines);
    }
    this.#write_moving();
  }
  #write_moving() {
    const { under, over } = this.#picture;
    if (under) under.of.setAttribute("d", `${path(under.one)}L${path(under.other.toReversed()).slice(1)}Z`);
    over.of.setAttribute("d", path(over.line));
  }

  // The canvas, right under the SVG. It is made anew for a screen of other colors.
  #lay() {
    this.#sizes?.disconnect();
    this.#canvas?.remove();
    this.#canvas = document.createElement("canvas");
    this.#canvas.className = "ink";
    this.#canvas.setAttribute("aria-hidden", "true");
    this.#space = colorSpace();
    this.#colors.clear();
    this.#context = this.#canvas.getContext("2d", { colorSpace: this.#space });
    this.#probe = document.createElement("canvas").getContext("2d", { colorSpace: this.#space, willReadFrequently: true });
    if (!this.#context || !this.#probe) throw new Error("no canvas");
    this.#canvas.addEventListener("contextlost", () => this.#turn(false));
    this.#canvas.addEventListener("contextrestored", () => {
      this.#size.prepared = null; // the canvas is empty, and the module tells what it changes
      this.#redraw();
    });
    this.#svg.before(this.#canvas);
    this.#size = { width: 0, height: 0, made: false };
    this.#sizes = new ResizeObserver(([entry]) => this.#resized(entry.devicePixelContentBoxSize?.[0]));
    try {
      this.#sizes.observe(this.#canvas, { box: "device-pixel-content-box" });
    } catch { // a browser that does not tell it
      this.#sizes.observe(this.#canvas);
    }
  }
  #resized(told) {
    const { left, right, top, bottom } = this.#canvas.getBoundingClientRect(), ratio = devicePixelRatio;
    const width = told?.inlineSize ?? Math.round(right * ratio) - Math.round(left * ratio);
    const height = told?.blockSize ?? Math.round(bottom * ratio) - Math.round(top * ratio);
    if (width === this.#size.width && height === this.#size.height) return;
    this.#size = { width, height, made: false };
    this.#redraw();
  }
  #listen() {
    const again = () => {
      this.#colors.clear();
      if (this.#module) this.#redraw();
    };
    // Another scale of the screen can leave the size in its pixels as it was, and a browser that
    // does not tell that size says nothing then.
    const scaled = () => {
      const now = matchMedia(`(resolution: ${devicePixelRatio}dppx)`);
      now.addEventListener("change", () => {
        if (this.#module) this.#resized();
        scaled();
      }, { once: true });
    };
    scaled();
    wide.addEventListener("change", () => {
      if (!this.#module) return;
      this.#lay();
      again();
    });
    for (const query of [chosen, matchMedia("(prefers-color-scheme: dark)")]) query.addEventListener("change", again);
    new MutationObserver(again).observe(document.documentElement, { attributeFilter: ["style", "class"] });
    window.visualViewport?.addEventListener("resize", () => {
      if (this.#module && this.on === visualViewport.scale > 1.01) this.#redraw();
    });
    addEventListener("beforeprint", () => this.#write());
  }

  // Whether the canvas has its size. The canvas is as large as the SVG.
  #ready() {
    const { width, height, made } = this.#size;
    if (!width || !height) return false;
    if (!made) {
      if (!this.#module.call("size", width, height)) throw new Error(`no room for ${width} x ${height} pixels`);
      this.#canvas.width = width;
      this.#canvas.height = height;
      this.#size.made = true;
    }
    this.#scale = devicePixelRatio; // not the canvas's width by the SVG's, which is no whole number
    return true;
  }

  #all({ clip, grid, under, middle, over, stays = 0 }) {
    const scale = this.#scale, module = this.#module;
    module.call("clip", clip.left * scale, clip.top * scale, clip.right * scale, clip.bottom * scale);
    this.#last = { under: under && this.#style(under.of), over: this.#style(over.of) };
    const ground = this.#ground(), lines = grid.map(({ of, across, down }) => {
      const { stroke, strokeWidth } = getComputedStyle(of), half = parseFloat(strokeWidth) / 2, at = across ?? down;
      return [Number(across !== undefined), (at - half) * scale, (at + half) * scale, this.#color(stroke)];
    });
    const { fill = 0, strength = 0 } = this.#last.under ?? {};
    const layers = middle.map(({ of, lines }) => ({ style: this.#style(of), lines }));
    const lay = ({ style, lines }) => {
      if (style.strength === 0 || lines.length === 0) return;
      for (const line of lines) this.#add(line, style);
      if (!module.call("lay", style.color, style.strength)) throw new Error("the curves are too long");
    };
    // The lowest layers stay in the module while they are the same arrays and the ground is the same,
    // as they are when a knob is turned.
    const lowest = layers.splice(0, stays), places = lowest.flatMap((each) => each.lines), { prepared } = this.#size;
    const look = JSON.stringify([ground, lines, fill, strength, clip, lowest.map(({ style }) => style)]);
    module.call("clear");
    if (prepared?.look !== look || places.length !== prepared.places.length || places.some((each, i) => each !== prepared.places[i])) {
      module.call("ground", ground);
      for (const line of lines) module.call("line", ...line);
      module.call("prepare", fill, strength);
      lowest.forEach(lay);
      module.call("settle");
      this.#size.prepared = { look, places };
    } else {
      module.call("clear_middle");
    }
    layers.forEach(lay);
    this.#moving(under?.one, under?.other, over.line);
  }
  // The columns in which the curves are others than those that were drawn last.
  #changes(curves) {
    const { drawn, over } = this.#last, { width } = this.#size, scale = this.#scale;
    if (!drawn) {
      this.#last.drawn = curves.map((each) => [...each]);
      return [0, width];
    }
    let begin = width, end = 0;
    curves.forEach((curve, which) => {
      const was = drawn[which], other = ([, y], i) => Math.abs(y - was[i][1]) * scale > LEAST;
      const first = curve.findIndex(other), last = curve.findLastIndex(other);
      if (first < 0) return;
      for (let i = first; i <= last; ++i) was[i] = curve[i];
      // A place bends the curve up to the second one beside it.
      const beside = over.width / 2 + 2, at = (i) => curve[Math.min(Math.max(i, 0), curve.length - 1)][0] * scale;
      begin = Math.min(begin, Math.floor(at(first - 2) - beside));
      end = Math.max(end, Math.ceil(at(last + 2) + beside));
    });
    return [begin, end];
  }
  #moving(one, other, line) {
    const module = this.#module, { under, over } = this.#last, { width, height } = this.#size;
    const [begin, end] = this.#changes(under ? [one, other, line] : [line]);
    if (begin >= end) return;
    if (under) {
      this.#put([...one, ...other]);
      module.call("area", one.length);
    }
    module.call("clear");
    this.#add(line, over);
    if (!module.call("draw", over.color, over.strength, begin, end)) throw new Error("the curves are too long");
    const pixels = module.view(module.call("pixels_at"), 4 * width * height);
    const image = new ImageData(new Uint8ClampedArray(pixels.buffer, pixels.byteOffset, pixels.length), width, height, { colorSpace: this.#space });
    const [left, right, top, bottom] = [0, 1, 2, 3].map((side) => module.call("changed", side));
    if (left < right && top < bottom) this.#context.putImageData(image, 0, 0, left, top, right - left, bottom - top);
  }
  #add(line, { width, round, on, off }) {
    this.#put(line);
    this.#module.call("add", line.length, width, round, on, off);
  }
  #put(points) {
    const module = this.#module;
    if (points.length > module.call("most_places_held")) throw new Error("the curve has too many places");
    const at = module.call("places_at"), { buffer } = module.view(at, 0), places = new Float32Array(buffer, at, 2 * points.length);
    for (let i = 0; i < points.length; ++i) {
      places[2 * i] = points[i][0] * this.#scale;
      places[2 * i + 1] = points[i][1] * this.#scale;
    }
  }

  #style(of) {
    const style = getComputedStyle(of), scale = this.#scale;
    const [on = 0, off = on] = style.strokeDasharray.split(/[ ,]+/).map(parseFloat).filter((each) => each > 0);
    return {
      color: style.stroke === "none" ? 0 : this.#color(style.stroke), fill: style.fill === "none" ? 0 : this.#color(style.fill),
      strength: Number(style.opacity), width: parseFloat(style.strokeWidth) * scale, round: Number(style.strokeLinecap === "round"),
      on: on * scale, off: off * scale,
    };
  }
  // What the page has behind the picture.
  #ground() {
    for (let each = this.#svg; each; each = each.parentElement) {
      const { backgroundColor } = getComputedStyle(each);
      if (!/^rgba\(.*, 0\)$/.test(backgroundColor)) return this.#color(backgroundColor);
    }
    return 0xffffff;
  }
  // The browser itself makes the numbers of a color for the canvas, so they are those of the page.
  #color(css) {
    if (!this.#colors.has(css)) {
      this.#probe.fillStyle = css;
      this.#probe.fillRect(0, 0, 1, 1);
      const [red, green, blue] = this.#probe.getImageData(0, 0, 1, 1).data;
      if (this.#colors.size > 100) this.#colors.clear();
      this.#colors.set(css, red << 16 | green << 8 | blue);
    }
    return this.#colors.get(css);
  }
}
