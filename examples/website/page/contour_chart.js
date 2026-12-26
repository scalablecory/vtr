// The chart on the page of Contour: how much louder each pitch gets, from 20 Hz to 20 kHz. The
// numbers are those of the module contour_live.wasm, from the filters that make the sound.
//
//   const chart = await Chart.load();
//   chart.set({ rate, strength, bass, treble, hold });
//   chart.hold(-3.2);         the bass is held back by so many decibels now
//   chart.show("boost");      the line is that of the simple boost
import { Module } from "./contour/module.js";

export const BOOST_HZ = 60; // where the simple boost stands
const LOW = 20, HIGH = 20000, POINTS = 145;
const TOP = 9, BOTTOM = -12; // decibels
const NAMED = [30, 60, 120, 400, 1000, 3000, 8000, 16000]; // for the table
const WITH = { original: "with the switch off", boost: "with the simple boost", contour: "with Contour" };
const at = (i) => LOW * (HIGH / LOW) ** (i / (POINTS - 1));
export const decibels = (value) => `${value > 0.04 ? "+" : value < -0.04 ? "\u2212" : ""}${Math.abs(value).toFixed(1)}`;
const pitch = (hz) => `${(hz < 200 ? Math.round(hz) : Number(hz.toPrecision(2))).toLocaleString("en")} Hz`;
const $ = (id) => document.getElementById(id);

// What `draw(count)`, a function of the module, says for each of the pitches, in dB.
export function heights(module, pitches, draw) {
  const at = module.call("points_at"), size = 16 * pitches.length;
  const points = () => new Float64Array(module.view(at, size).buffer, at, size / 8);
  points().set(pitches.flatMap((hz) => [hz, 0]));
  draw(pitches.length);
  return [...points()].filter((_, i) => i % 2);
}

export class Chart {
  #module;
  #now = null;
  #held = 0;
  #voice = "contour";
  #line = []; // in dB, for each `at`
  #pointer = null; // the place of the mouse, from 0 to 1
  #size = { width: 0, height: 0, left: 0, right: 0, top: 0, bottom: 0 };

  static async load() {
    const chart = new Chart();
    chart.#module = await Module.load("contour/contour_live.wasm");
    new ResizeObserver(() => chart.#frame()).observe($("chart"));
    const svg = $("chart");
    svg.addEventListener("pointermove", (event) => {
      const box = svg.getBoundingClientRect(), { left, width, right } = chart.#size;
      const part = (event.clientX - box.left - left) / (width - left - right);
      chart.#pointer = part >= 0 && part <= 1 ? part : null;
      chart.#point();
    });
    svg.addEventListener("pointerleave", () => {
      chart.#pointer = null;
      chart.#point();
    });
    return chart;
  }

  // The knobs, and the sample rate of the file. `held` starts at 0 again without `hold`.
  set(now) {
    this.#now = now;
    if (!now.hold) this.#held = 0;
    if (!this.#module.call("shape_of", now.rate, now.strength, now.bass, now.treble))
      throw new Error("no curve for these knobs");
    this.#draw();
  }
  // How far the player has to turn a song down whose highest samples are these, 0 or less.
  room({ filePeak, peak }) {
    return this.#module.call("room_for", filePeak, peak);
  }
  // What is heard, and so what the line is of: "original", "boost" or "contour".
  show(voice) {
    if (this.#voice === voice) return;
    this.#voice = voice;
    $("chart").dataset.voice = voice;
    this.#draw();
  }
  hold(held) {
    if (this.#held === held) return;
    this.#held = held;
    this.#draw();
  }

  // The bass is held back by Contour alone.
  get #holds() { return this.#now.hold && this.#voice === "contour"; }
  // The pitch of the peak that is marked, or 0.
  #peak() {
    if (this.#voice === "original" || this.#holds) return 0; // while it holds, the hill sinks and rises
    if (this.#voice === "contour") return this.#module.call("top_hz");
    return this.#heights(0, [BOOST_HZ])[0] >= 0.05 ? BOOST_HZ : 0;
  }
  #heights(held, pitches) {
    if (this.#voice === "original") return pitches.map(() => 0);
    if (this.#voice === "boost") return heights(this.#module, pitches, (count) => this.#module.call("draw_boost", count));
    return heights(this.#module, pitches, (count) => this.#module.call("draw", count, held));
  }
  #x(hz) {
    const { width, left, right } = this.#size;
    return left + (width - left - right) * Math.log(hz / LOW) / Math.log(HIGH / LOW);
  }
  #y(db) {
    const { height, top, bottom } = this.#size;
    return top + (height - top - bottom) * (TOP - db) / (TOP - BOTTOM);
  }
  #places(heights) {
    return heights.map((db, i) => `${this.#x(at(i)).toFixed(1)} ${this.#y(db).toFixed(1)}`);
  }

  // The parts that depend on the size alone.
  #frame() {
    const { width, height } = $("chart").getBoundingClientRect();
    if (!width || (width === this.#size.width && height === this.#size.height)) return;
    this.#size = { width, height, left: 62, right: 12, top: 12, bottom: 48 };
    $("chart").setAttribute("viewBox", `0 0 ${width} ${height}`);
    const end = width - this.#size.right, low = height - this.#size.bottom;
    const text = (x, y, words, more = "") => `<text x="${x}" y="${y}" ${more}>${words}</text>`;
    let grid = "";
    for (const db of [6, 0, -6, -12])
      grid += `<path class="${db ? "" : "zero"}" d="M${this.#size.left} ${this.#y(db)}H${end}"/>`
        + text(this.#size.left - 8, this.#y(db) + 4, `${db ? decibels(db).replace(".0", "") : 0} dB`,'text-anchor="end"');
    for (const [hz, words, what] of [[60, "60 Hz", "bass drum"], [1000, "1,000 Hz", "voices"], [10000, "10,000 Hz", "cymbals"]])
      grid += `<path d="M${this.#x(hz)} ${this.#size.top}V${low}"/>`
        + text(this.#x(hz), low + 19, what, 'class="what" text-anchor="middle"')
        + text(this.#x(hz), low + 37, words, 'text-anchor="middle"');
    $("grid").innerHTML = grid;
    const inside = $("inside");
    for (const [name, value] of Object.entries({ x: this.#size.left, y: this.#size.top, width: end - this.#size.left, height: low - this.#size.top }))
      inside.setAttribute(name, value);
    if (this.#now) this.#draw();
  }
  #draw() {
    if (!this.#size.width || !this.#now) return;
    const all = Array.from({ length: POINTS }, (_, i) => at(i)), hold = this.#holds;
    this.#line = this.#heights(this.#held, all);
    $("line").setAttribute("d", `M${this.#places(this.#line).join(" ")}`);
    const top = this.#peak();
    $("summit").toggleAttribute("hidden", !top);
    if (top) {
      const x = this.#x(top), y = this.#y(this.#heights(0, [top])[0]);
      $("summit-dot").setAttribute("cx", x);
      $("summit-dot").setAttribute("cy", y);
      $("summit-says").setAttribute("x", x);
      $("summit-says").setAttribute("y", y - 14);
      $("summit-says").textContent = pitch(top);
    }
    $("between").toggleAttribute("hidden", !hold);
    if (hold) { // the ways that the line can go
      const most = this.#module.call("most_held_db"), low = this.#size.height - this.#size.bottom - 5;
      const around = [...this.#places(this.#heights(0, all)), ...this.#places(this.#heights(most, all)).reverse()];
      $("area").setAttribute("d", `M${around.join(" ")}Z`);
      for (const [id, hz, held, down] of [["while-soft", 62, 0, -9], ["while-loud", 75, most, 19]]) {
        $(id).setAttribute("x", this.#x(hz));
        $(id).setAttribute("y", Math.min(this.#y(this.#heights(held, [hz])[0]) + down, low));
      }
    }
    this.#point();
    this.#words();
  }
  // What the line says, for who does not see it.
  #words() {
    const hold = this.#holds, soft = this.#heights(0, NAMED);
    const loud = hold ? this.#heights(this.#module.call("most_held_db"), NAMED) : soft;
    const said = (heights) => `${decibels(heights[1])} dB at 60 Hz, ${decibels(heights[4])} dB at 1,000 Hz, ${decibels(heights[7])} dB at 16,000 Hz`;
    const label = `How much louder each pitch gets ${WITH[this.#voice]}: ${said(soft)}${hold ? `. While the bass is loud, ${decibels(loud[1])} dB at 60 Hz` : ""}`;
    if ($("chart").getAttribute("aria-label") === label) return; // only the bass is held, more or less
    $("chart").setAttribute("aria-label", label);
    const row = (name, cells) => `<tr><th scope="row">${name}</th>${cells.map((cell) => `<td>${cell}</td>`).join("")}</tr>`;
    $("numbers").innerHTML = `<thead><tr><th scope="col">Pitch</th>${NAMED.map((hz) => `<th scope="col">${pitch(hz)}</th>`).join("")}</tr></thead><tbody>`
      + row(hold ? "bass is soft" : "louder by, dB", soft.map(decibels)) + (hold ? row("bass is loud", loud.map(decibels)) : "") + "</tbody>";
  }
  // The place under the mouse.
  #point() {
    const shown = this.#pointer !== null && this.#line.length > 0, tip = $("tip");
    $("cross").toggleAttribute("hidden", !shown);
    tip.hidden = !shown;
    if (!shown) return;
    const i = Math.round(this.#pointer * (POINTS - 1)), x = this.#x(at(i)), y = this.#y(this.#line[i]);
    $("cross-line").setAttribute("d", `M${x} ${this.#size.top}V${this.#size.height - this.#size.bottom}`);
    $("dot").setAttribute("cx", x);
    $("dot").setAttribute("cy", Math.min(y, this.#size.height - this.#size.bottom));
    tip.innerHTML = `<b>${decibels(this.#line[i])} dB</b> at ${pitch(at(i))}`;
    tip.style.left = `${Math.min(Math.max(x, 70), this.#size.width - 70)}px`;
    tip.style.top = `${Math.max(y - 12, 34)}px`;
  }
}
