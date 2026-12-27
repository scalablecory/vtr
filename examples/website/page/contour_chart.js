// The picture on the page of Contour: how much louder each pitch gets, from 15 Hz to 20 kHz, with
// Contour and with the simple boost, and where Contour's peak goes as the bass knob turns: thin
// lines for its other settings, and a thick one through their tops. With a movement there is a
// dashed line for its deepest place, and Contour's line goes there and back while the song plays.
// The numbers are those of the module contour_live.wasm, from the filters that make the sound. A
// drag of the peak turns the knob.
//
//   const chart = await Chart.load((bass) => ...);   what a drag asks for, from 0 to 1
//   chart.set({ rate, bass, treble, movement });     the file's sample rate, and the knobs
//   chart.show("boost");                             what is heard: that line is the thick one
//   chart.move(place);                               where the bass knob is, as player.js tells it;
//                                                    0 is where it was set
//   chart.top, chart.high                            of Contour as it is set, { hz, db }: the top of
//                                                    the bass and of the treble, or null
//   chart.stands                                   the top of the simple boost
import { Module } from "./contour/module.js";
import { Ink } from "./curve_ink.js";

export const BOOST_HZ = 60; // where the simple boost stands
const LOW = 15, HIGH = 20000, POINTS = 361;
const TOP = 19.5, BOTTOM = -2; // decibels
const FAN = 0.1; // of the knob, between two thin lines
export const NAMED = { yellow: 0.6, orange: 0.8, red: 1 }; // as in vtr/contour/enhancer.hpp
const LISTED = [25, 40, 60, 120, 250, 1000, 5000, 10000, 17000]; // for the table
const PITCHES = Array.from({ length: POINTS }, (_, i) => LOW * (HIGH / LOW) ** (i / (POINTS - 1)));
export const decibels = (value) => `${value > 0.04 ? "+" : value < -0.04 ? "\u2212" : ""}${Math.abs(value).toFixed(1)}`;
const spelled = new Intl.NumberFormat("en");
export const pitch = (hz) => `${spelled.format(hz < 200 ? Math.round(hz) : Number(hz.toPrecision(2)))} Hz`;
const $ = (id) => document.getElementById(id);

// The curves of the module, for the knobs that were set last.
export class Curves {
  #module;

  static async load() {
    const curves = new Curves();
    curves.#module = await Module.load("contour/contour_live.wasm");
    return curves;
  }
  set({ rate, bass, treble }) {
    if (!this.#module.call("shape_of", rate, bass, treble)) throw new Error("no curve for these knobs");
  }
  // From here on `contour` and `top` are those of that place of the bass knob, until the next `set`.
  move(place) { this.#module.call("move", place); }
  // The deepest place that the movement takes it to.
  deepest({ bass, movement }) { return this.#module.call("deepest", bass, movement); }
  // In dB, for each of the pitches.
  contour(pitches) { return this.#heights(pitches, "draw"); }
  boost(pitches) { return this.#heights(pitches, "draw_boost"); }
  // The top of Contour's bass, or null when none is raised; and that of the treble.
  top(of = "top_hz") {
    const hz = this.#module.call(of);
    return hz ? { hz, db: this.contour([hz])[0] } : null;
  }
  #heights(pitches, draw) {
    const at = this.#module.call("points_at"), size = 16 * pitches.length;
    const points = () => new Float64Array(this.#module.view(at, size).buffer, at, size / 8);
    const given = points();
    pitches.forEach((hz, i) => { given[2 * i] = hz; });
    this.#module.call(draw, pitches.length);
    const made = points(); // anew: the module's memory can have grown
    return pitches.map((_, i) => made[2 * i + 1]);
  }
}

export class Chart {
  #curves;
  #ink; // draws the curves, or leaves them to the SVG
  #grid = []; // the lines under them, for #ink
  #now = null;
  #lines = { contour: [], boost: [] }; // in dB, for each of PITCHES
  #boost = 0; // the top of the simple one, in dB
  #fan = { key: "", lines: [], tops: [] }; // for the other knobs: some settings, and the top of each
  // #fan as it is drawn: { of, size, across, lines, way, flat }: how far across each of PITCHES is, and
  // the lines in places of the picture.
  #still = {};
  #deep = null; // where the movement gets to: { heights, listed, top }, or null without one
  #moves = { place: 0, top: null, frame: 0 }; // the knob just now, and the frame of the screen to come
  #pointer = null; // the place of the mouse, from 0 to 1
  #size = { width: 0, height: 0, left: 0, right: 0, top: 0, bottom: 0 };
  top = null;
  high = null;

  static async load(turn) {
    const chart = new Chart(), svg = $("chart");
    chart.#curves = await Curves.load();
    chart.#ink = await Ink.load(svg, () => { if (chart.#now) chart.#draw(); });
    new ResizeObserver(() => chart.#frame()).observe(svg);
    const part = (event) => {
      const { left, width, right } = chart.#size;
      return (event.clientX - svg.getBoundingClientRect().left - left) / (width - left - right);
    };
    let drags = false;
    const drag = (event) => turn(chart.#under(LOW * (HIGH / LOW) ** part(event)));
    svg.addEventListener("pointerdown", (event) => {
      if (event.button !== 0 || part(event) > 0.33) return; // above the bass there is nothing to take
      drags = true;
      svg.setPointerCapture(event.pointerId);
      drag(event);
    });
    for (const end of ["pointerup", "pointercancel"]) svg.addEventListener(end, () => { drags = false; });
    svg.addEventListener("pointermove", (event) => {
      const at = part(event);
      chart.#pointer = at >= 0 && at <= 1 ? at : null;
      if (drags) drag(event);
      else chart.#point();
    });
    svg.addEventListener("pointerleave", () => {
      chart.#pointer = null;
      chart.#point();
    });
    return chart;
  }

  set(now) {
    this.#now = now;
    this.#all();
    this.#curves.set(now);
    this.top = this.#curves.top();
    this.high = this.#curves.top("treble_top_hz");
    this.#lines.boost = this.#curves.boost(PITCHES);
    [this.#boost] = this.#curves.boost([BOOST_HZ]);
    this.#deep = this.#deepest();
    this.#words();
    this.#follow();
    this.#draw();
  }
  move(place) {
    this.#moves.place = place;
    this.#moves.frame ||= requestAnimationFrame(() => {
      this.#moves.frame = 0;
      this.#follow();
      this.#drawMoving();
      this.#point();
    });
  }
  #follow() {
    this.#curves.move(this.#moves.place);
    this.#lines.contour = this.#curves.contour(PITCHES);
    this.#moves.top = this.#curves.top();
  }
  // The top of the simple boost, or null when it raises nothing.
  get stands() { return this.top && { hz: BOOST_HZ, db: this.#boost }; }
  // What is heard: "original", "boost" or "contour".
  show(voice) {
    if ($("chart").dataset.voice === voice) return;
    $("chart").dataset.voice = voice;
    this.#paint(); // the sheet gives the lines other widths
  }

  // The setting whose top is nearest to that pitch.
  #under(hz) {
    const { tops } = this.#fan;
    let best = tops[0];
    for (const one of tops) if (Math.abs(Math.log(one.hz / hz)) < Math.abs(Math.log(best.hz / hz))) best = one;
    return best.bass;
  }
  // All settings, which change with the other knob and the rate only.
  #all() {
    const { rate, treble } = this.#now, key = `${rate} ${treble}`;
    if (key === this.#fan.key) return;
    this.#fan = { key, lines: [], tops: [] };
    for (let i = 0; i <= 100; ++i) {
      const bass = i / 100;
      this.#curves.set({ rate, treble, bass });
      const top = this.#curves.top();
      if (top) this.#fan.tops.push({ bass, ...top });
      if (i > 0 && i % (100 * FAN) === 0) this.#fan.lines.push(this.#curves.contour(PITCHES));
    }
  }
  #deepest() {
    if (!this.#now.movement || !this.top) return null;
    this.#curves.move(this.#curves.deepest(this.#now));
    const deep = { heights: this.#curves.contour(PITCHES), listed: this.#curves.contour(LISTED), top: this.#curves.top() };
    this.#curves.move(0);
    return deep;
  }
  #x(hz) {
    const { width, left, right } = this.#size;
    return left + (width - left - right) * Math.log(hz / LOW) / Math.log(HIGH / LOW);
  }
  #y(db) {
    const { height, top, bottom } = this.#size;
    return top + (height - top - bottom) * (TOP - db) / (TOP - BOTTOM);
  }
  #line(heights) { return heights.map((db, i) => [this.#still.across[i], this.#y(db)]); }

  // The parts that depend on the size alone.
  #frame() {
    const { width, height } = $("chart").getBoundingClientRect();
    if (!width || (width === this.#size.width && height === this.#size.height)) return;
    this.#size = { width, height, left: 66, right: width > 440 ? 12 : 18, top: 12, bottom: 48 };
    for (const id of ["chart", "under"]) $(id).setAttribute("viewBox", `0 0 ${width} ${height}`);
    const end = width - this.#size.right, low = height - this.#size.bottom;
    const text = (x, y, words, more = "") => `<text x="${x}" y="${y}" ${more}>${words}</text>`;
    // The lines lie under the curves, in an SVG of their own, and the words over them.
    let grid = "", says = "";
    const at = []; // of each line
    for (const db of [15, 10, 5, 0]) {
      grid += `<path class="${db ? "" : "zero"}" d="M${this.#size.left} ${this.#y(db)}H${end}"/>`;
      at.push({ down: this.#y(db) });
      says += text(this.#size.left - 8, this.#y(db) + 4, `${db ? `+${db}` : 0} dB`, 'text-anchor="end"');
    }
    const named = [[25, "25 Hz", width > 440 ? "deepest notes" : "deepest"], [250, "250 Hz", "warmth"], [10000, "10,000 Hz", "cymbals"]];
    if (width > 440) named.push([1000, "1,000 Hz", "voices"]);
    if (width > 1000) named.push([60, "60 Hz", "bass drum"]);
    for (const [hz, words, what] of named) {
      grid += `<path d="M${this.#x(hz)} ${this.#size.top}V${low}"/>`;
      at.push({ across: this.#x(hz) });
      says += text(this.#x(hz), low + 19, what, 'class="what" text-anchor="middle"')
        + text(this.#x(hz), low + 37, words, 'text-anchor="middle"');
    }
    $("grid").innerHTML = grid;
    this.#grid = at.map((line, i) => ({ of: $("grid").children[i], ...line }));
    $("scales").innerHTML = says;
    const inside = $("inside");
    for (const [name, value] of Object.entries({ x: this.#size.left, y: this.#size.top, width: end - this.#size.left, height: low - this.#size.top }))
      inside.setAttribute(name, value);
    if (this.#now) this.#draw();
  }
  #draw() {
    if (!this.#size.width) return;
    const { tops, lines } = this.#fan, place = (top) => this.#place(top);
    if (this.#still.of !== this.#fan || this.#still.size !== this.#size) {
      this.#still = { of: this.#fan, size: this.#size, across: PITCHES.map((hz) => this.#x(hz)) };
      this.#still.lines = lines.map((line) => this.#line(line));
      this.#still.way = tops.map(place);
      this.#still.flat = [place({ hz: LOW, db: 0 }), place({ hz: HIGH, db: 0 })];
      $("lamps").innerHTML = Object.entries(NAMED).map(([name, bass]) => {
        const [x, y] = place(tops.find((top) => top.bass === bass));
        return `<circle class="${name}" cx="${x.toFixed(1)}" cy="${y.toFixed(1)}" r="4.5"/>`;
      }).join("");
    }
    const stands = this.#boost >= 1.5; // or the words would be on the line of 0 dB
    $("stands").toggleAttribute("hidden", !stands);
    if (stands) this.#mark("stands", place({ hz: BOOST_HZ, db: this.#boost }), pitch(BOOST_HZ), this.#narrow ? [66, 4] : [0, 27]);
    this.#drawSummit();
    this.#paint();
    this.#point();
  }
  // What changes while the bass knob moves by itself.
  #drawMoving() {
    if (!this.#size.width || !this.#now) return;
    this.#drawSummit();
    this.#ink.move(this.#moving());
  }
  // The area between the two lines, and Contour's.
  #moving() {
    const line = this.#line(this.#lines.contour);
    return { one: line, other: this.#line(this.#lines.boost), line };
  }
  // All curves, for #ink, in the order in which they lie on each other.
  #paint() {
    if (!this.#size.width || !this.#now) return;
    const { width, height, left, right, top, bottom } = this.#size, { one, other, line } = this.#moving();
    const of = (id, ...lines) => ({ of: $(id), lines });
    this.#ink.show({
      clip: { left, top, right: width - right, bottom: height - bottom }, grid: this.#grid,
      under: { of: $("more"), one, other },
      middle: [
        of("fan", ...this.#still.lines), of("way", this.#still.way), of("flat", this.#still.flat),
        of("boost", other), of("deep", ...(this.#deep ? [this.#line(this.#deep.heights)] : [])),
      ],
      over: { of: $("line"), line }, stays: 3,
    });
  }
  #drawSummit() {
    const { top } = this.#moves;
    $("summit").toggleAttribute("hidden", !top);
    if (top) this.#mark("summit", this.#place(top), pitch(top.hz), this.#narrow ? [36, -13] : [28, -12]); // off the lamps of the next settings
  }
  #place({ hz, db }) { return [this.#x(hz), this.#y(db)]; }
  // Where the words of the two tops would cover a line, or each other.
  get #narrow() { return this.#size.width < 560; }
  #mark(id, [x, y], words, [right, down]) {
    const [dot, says] = $(id).children;
    dot.setAttribute("cx", x);
    dot.setAttribute("cy", y);
    says.setAttribute("x", x + right);
    says.setAttribute("y", y + down);
    says.textContent = words;
  }
  // What the picture says, for who does not see it.
  #words() {
    const { tops } = this.#fan, [first, last] = [tops.find(({ bass }) => bass === 0.2), tops.at(-1)];
    const said = ({ hz, db }) => `${decibels(db)} dB at ${pitch(hz)}`;
    $("chart").setAttribute("aria-label", "How much louder each pitch gets. "
      + (this.top ? `Contour's peak is ${said(this.top)}, the simple boost's ${said({ hz: BOOST_HZ, db: this.#boost })}. ` : "The bass is not raised. ")
      + (this.#deep ? `With the beat, Contour's goes down to ${said(this.#deep.top)} and back. ` : "")
      + (this.high ? `The treble's, the same in both, is ${said(this.high)}. ` : "")
      + `As the bass knob turns up, Contour's peak grows and slides down, from ${said(first)} to ${said(last)}; the simple boost's stands at ${pitch(BOOST_HZ)}.`);
    const still = this.#curves.contour(LISTED); // and the row of the deepest is there without a movement too
    const cells = this.#table(), listed = [...still, ...(this.#deep?.listed ?? still), ...this.#curves.boost(LISTED)];
    listed.forEach((db, i) => { cells[i].textContent = decibels(db); });
  }
  // The cells of the table, row by row.
  #table() {
    const numbers = $("numbers");
    if (!numbers.rows.length) {
      const row = (name) => `<tr><th scope="row">${name}</th>${"<td></td>".repeat(LISTED.length)}</tr>`;
      numbers.innerHTML = `<thead><tr><th scope="col">Louder by, dB</th>${LISTED.map((hz) => `<th scope="col">${pitch(hz)}</th>`).join("")}</tr></thead><tbody>`
        + row("Contour") + row("Contour at its deepest") + row("Simple boost") + "</tbody>";
    }
    return numbers.querySelectorAll("td");
  }
  // The place under the mouse.
  #point() {
    const shown = this.#pointer !== null && this.#now !== null, tip = $("tip");
    $("cross").toggleAttribute("hidden", !shown);
    tip.hidden = !shown;
    if (!shown) return;
    const i = Math.round(this.#pointer * (POINTS - 1)), x = this.#x(PITCHES[i]);
    const { contour, boost } = this.#lines, y = this.#y(Math.max(contour[i], boost[i]));
    $("cross").setAttribute("d", `M${x} ${this.#size.top}V${this.#size.height - this.#size.bottom}`);
    tip.innerHTML = `${pitch(PITCHES[i])}: <b>Contour ${decibels(contour[i])} dB</b>, simple boost ${decibels(boost[i])} dB`;
    const half = tip.offsetWidth / 2;
    tip.style.left = `${Math.min(Math.max(x, half), this.#size.width - half)}px`;
    tip.style.top = `${Math.max(y - 40, 34)}px`;
  }
}
