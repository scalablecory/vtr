// The two pictures on the page of Contour that say what makes it more than a boost. Every line is
// computed by the module contour_live.wasm, from the filters that make the sound.
//
// Travel: all settings of the bass knob at once, for Contour and for an ordinary boost, with a
// thick line through their tops: it leans, and the other one stands upright. A drag of the top
// turns the knob.
// Lift: how much a soft and a loud bass is raised, with `hold` and by an ordinary boost, and a dot
// for the bass that plays now.
//
//   const travel = await Travel.load((bass) => ...);        what a drag asks for, in dB
//   travel.set({ rate, strength, bass, treble });
//   const lift = await Lift.load();
//   lift.set({ rate, strength, bass, treble, hold });
//   lift.now({ loud: -23.5, held: -2.1 }); lift.now(null)   the song now, in dB; nothing plays
import { Module } from "./contour/module.js";
import { decibels, heights } from "./contour_chart.js";

const $ = (id) => document.getElementById(id);
const MOST = 5.5, STEP = 0.5; // the settings that are drawn: 0 to MOST dB at 60 Hz
const BOOST_HZ = 60; // where the ordinary boost stands
const text = (x, y, words, more = "") => `<text x="${x.toFixed(1)}" y="${y.toFixed(1)}" ${more}>${words}</text>`;
const path = (points, kind) => `<path class="${kind}" d="M${points.map(([x, y]) => `${x.toFixed(1)} ${y.toFixed(1)}`).join(" ")}"/>`;
const dot = ([x, y], kind) => `<circle class="mark ${kind}" cx="${x.toFixed(1)}" cy="${y.toFixed(1)}" r="9"/>`;

// The curves of the module, for the knobs that were set last.
class Curves {
  #module;

  static async load() {
    const curves = new Curves();
    curves.#module = await Module.load("contour/contour_live.wasm");
    return curves;
  }
  set({ rate, strength, bass, treble }) {
    if (!this.#module.call("shape_of", rate, strength, bass, treble))
      throw new Error("no curve for these knobs");
  }
  contour(pitches, held = 0) {
    return heights(this.#module, pitches, (count) => this.#module.call("draw", count, held));
  }
  boost(pitches) {
    return heights(this.#module, pitches, (count) => this.#module.call("draw_boost", count));
  }
  // The top of Contour's bass, [Hz, dB], or null when none is raised.
  top() {
    const hz = this.#module.call("top_hz");
    return hz ? [hz, this.contour([hz])[0]] : null;
  }
  heldAt(loud) { return this.#module.call("held_at", loud); }
}

// An <svg> whose units are the screen's, with two axes. `x` and `y` are from and to; `log` is for
// pitches.
class Plot {
  #svg;
  #size = null;

  constructor(svg, resized) {
    this.#svg = svg;
    new ResizeObserver(() => {
      const { width, height } = svg.getBoundingClientRect();
      if (!width || (width === this.#size?.width && height === this.#size.height)) return;
      this.#size = { width, height };
      svg.setAttribute("viewBox", `0 0 ${width} ${height}`);
      resized();
    }).observe(svg);
  }
  get ready() { return this.#size !== null; }
  axes(x, y, { log = false } = {}) {
    const { width, height } = this.#size, top = 16, bottom = height - 50;
    const left = 58, right = width - 28; // half of the last pitch's name is beyond
    const part = (value, [from, to], bent) => (bent ? Math.log(value / from) / Math.log(to / from) : (value - from) / (to - from));
    this.box = { left, right, top, bottom };
    this.x = (value) => left + (right - left) * part(value, x, log);
    this.y = (value) => bottom - (bottom - top) * part(value, y, false);
  }
  // What the pointer is over, as a value of the first axis; the axis is one of pitches.
  pitch({ clientX }, [from, to]) {
    const { left, right } = this.box, at = (clientX - this.#svg.getBoundingClientRect().left - left) / (right - left);
    return from * (to / from) ** Math.min(Math.max(at, 0), 1);
  }
  grid(across, up, under) {
    const { left, right, top, bottom } = this.box;
    return across.map(([value, words]) => `<path class="grid" d="M${this.x(value)} ${top}V${bottom}"/>${text(this.x(value), bottom + 21, words, 'text-anchor="middle"')}`).join("")
      + up.map(([value, words]) => `<path class="grid${value === 0 ? " zero" : ""}" d="M${left} ${this.y(value)}H${right}"/>${text(left - 8, this.y(value) + 5, words, 'text-anchor="end"')}`).join("")
      + text((left + right) / 2, bottom + 43, under, 'text-anchor="middle"');
  }
  // What stays inside of the axes.
  inside(drawn) {
    const { left, right, top, bottom } = this.box, id = `in-${this.#svg.id}`;
    return `<clipPath id="${id}"><rect x="${left}" y="${top}" width="${right - left}" height="${bottom - top}"/></clipPath><g clip-path="url(#${id})">${drawn}</g>`;
  }
  show(drawn, label) {
    this.#svg.innerHTML = drawn;
    this.#svg.setAttribute("aria-label", label);
  }
}

const PITCHES = [20, 500], LEVELS = [-8, 8];
const across = Array.from({ length: 81 }, (_, i) => 20 * 25 ** (i / 80));

export class Travel {
  #curves;
  #now = null;
  #fan = null; // for the other knobs, by `#key`: the curves, and where their tops are
  #key = "";
  #lean;
  #still;

  static async load(turn) {
    const travel = new Travel();
    travel.#curves = await Curves.load();
    travel.#lean = new Plot($("lean"), () => travel.#draw());
    travel.#still = new Plot($("still"), () => travel.#draw());
    const drag = (event) => {
      if (!(event.buttons & 1) || !travel.#fan) return;
      const bass = travel.#under(travel.#lean.pitch(event, PITCHES));
      if (bass !== null) turn(bass);
    };
    $("lean").addEventListener("pointerdown", (event) => {
      if (event.button !== 0) return;
      $("lean").setPointerCapture(event.pointerId);
      drag(event);
    });
    $("lean").addEventListener("pointermove", drag);
    return travel;
  }
  set(now) {
    this.#now = now;
    this.#draw();
  }
  // The setting whose top is nearest to that pitch; null when no setting has one.
  #under(hz) {
    const tops = this.#fan.tops;
    if (tops.length === 0) return null;
    let best = tops[0];
    for (const one of tops) if (Math.abs(Math.log(one.hz / hz)) < Math.abs(Math.log(best.hz / hz))) best = one;
    return best.bass;
  }
  // All settings, which change with the other knobs only.
  #all() {
    const { rate, strength, treble } = this.#now, key = `${rate} ${strength} ${treble}`;
    if (key === this.#key) return;
    this.#key = key;
    this.#fan = { contour: [], boost: [], tops: [] };
    for (let i = 0; i <= MOST * 10; ++i) {
      const bass = i / 10;
      this.#curves.set({ ...this.#now, bass });
      const top = this.#curves.top();
      if (top) this.#fan.tops.push({ bass, hz: top[0], db: top[1] });
      if (i % (STEP * 10)) continue;
      this.#fan.contour.push(this.#curves.contour(across));
      this.#fan.boost.push(this.#curves.boost(across));
    }
  }
  #draw() {
    if (!this.#now || !this.#lean.ready || !this.#still.ready) return;
    this.#all();
    this.#curves.set(this.#now);
    const top = this.#curves.top(), [lift] = this.#curves.boost([BOOST_HZ]), { contour, boost, tops } = this.#fan;
    const pitches = [[20, "20"], [60, "60"], [120, "120"], [250, "250"], [500, "500 Hz"]];
    const levels = [[-6, "\u22126"], [0, "0"], [6, "+6 dB"]];
    const draw = (plot, all, now, thick, at, words, label) => {
      plot.axes(PITCHES, LEVELS, { log: true });
      const line = (levels) => levels.map((db, i) => [plot.x(across[i]), plot.y(db)]);
      const place = at && [plot.x(at[0]), plot.y(at[1])];
      plot.show(plot.grid(pitches, levels, "pitch") + plot.inside(all.map((one) => path(line(one), "thin")).join("") + path(line(now), "now")
        + (thick.length > 1 ? path(thick.map(([hz, db]) => [plot.x(hz), plot.y(db)]), "way") : ""))
        + (place ? dot(place, "") : "")
        + (place ? text(place[0], place[1] - 20, words, 'class="says" text-anchor="middle"') : text(plot.x(100), plot.y(6), words, 'class="says" text-anchor="middle"')), label);
    };
    const round = (hz) => `${Math.round(hz)} Hz`, first = tops[0], last = tops.at(-1);
    const way = first ? `From 0 to ${decibels(MOST)} dB its top slides from ${round(first.hz)} to ${round(last.hz)}` : "At this strength it has no top";
    draw(this.#lean, contour, this.#curves.contour(across), tops.map(({ hz, db }) => [hz, db]), top, top ? round(top[0]) : "no top: the bass is not raised",
      `Contour at all settings of the bass knob. ${way}. ${top ? `Now it is at ${round(top[0])}` : "Now it has none, since the bass is not raised"}.`);
    draw(this.#still, boost, this.#curves.boost(across), boost.length && this.#now.strength > 0 ? [[BOOST_HZ, 0], [BOOST_HZ, Math.max(...boost.at(-1))]] : [], [BOOST_HZ, lift], round(BOOST_HZ),
      `An ordinary boost at all settings. Its top stands at ${round(BOOST_HZ)}.`);
  }
}

const SOFT = -50; // the left end of the axis, in dB

export class Lift {
  #curves;
  #plot;
  #knobs = null;
  #song = null;

  static async load() {
    const lift = new Lift();
    lift.#curves = await Curves.load();
    lift.#plot = new Plot($("lift"), () => lift.#draw());
    return lift;
  }
  set(knobs) {
    this.#knobs = knobs;
    this.#draw();
  }
  now(song) {
    this.#song = song;
    this.#place();
  }
  #draw() {
    if (!this.#knobs || !this.#plot.ready) return;
    this.#curves.set(this.#knobs);
    const plot = this.#plot, louds = Array.from({ length: 1 - SOFT }, (_, i) => SOFT + i);
    const at = (held) => this.#curves.contour([BOOST_HZ], held)[0], held = louds.map((loud) => at(this.#curves.heldAt(loud)));
    const most = at(0), least = held.at(-1), bottom = Math.min(least, 0) - 2.2, top = Math.max(most, 0) + 2.2;
    plot.axes([SOFT, 0], [bottom, top]);
    const steps = [];
    for (let db = Math.ceil(bottom / 3) * 3; db <= top; db += 3) steps.push([db, db ? decibels(db).replace(".0", "") : "0 dB"]);
    const line = louds.map((loud, i) => [plot.x(loud), plot.y(held[i])]);
    plot.show(plot.grid([[-40, "\u221240 dB"], [-20, "\u221220"], [0, "0"]], steps, "how loud the bass of the song is")
      + path([[plot.x(SOFT), plot.y(most)], [plot.x(0), plot.y(most)]], "level") + path(line, "way")
      + text(plot.x(-1), plot.y(most) - 12, `ordinary boost: ${decibels(most)} dB`, 'class="says" text-anchor="end"')
      + text(plot.x(-1), plot.y(least) + 26, `held back: ${decibels(least)} dB`, 'class="says" text-anchor="end"')
      + '<circle class="mark" id="playing" r="9" hidden/>',
    `How much the bass at 60 Hz is raised. By an ordinary boost: ${decibels(most)} dB, however loud it is. By Contour with the bass held back: ${decibels(held[0])} dB while it is soft, less from about \u2212${Math.abs(louds[held.findIndex((db) => db < most - 0.1)] ?? 0)} dB on, and ${decibels(least)} dB where it is loud.`);
    this.#place();
  }
  // Only the dot moves with the song, some 30 times a second.
  #place() {
    const mark = $("playing");
    if (!mark) return;
    mark.toggleAttribute("hidden", !this.#song);
    if (!this.#song) return;
    const { loud, held } = this.#song;
    mark.setAttribute("cx", this.#plot.x(Math.min(Math.max(loud, SOFT), 0)));
    mark.setAttribute("cy", this.#plot.y(this.#curves.contour([BOOST_HZ], held)[0]));
  }
}
