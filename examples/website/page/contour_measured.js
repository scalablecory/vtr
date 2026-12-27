// The picture on the page of Contour of where its curves come from: dots, what was measured of a
// real unit at five settings of its knob (measured.js, which make_site.py makes), and lines, what
// Contour gives at the same ones.
//
//   (await Measured.load()).worst      the most that a dot is beside its line, in dB
import { Curves } from "./contour_chart.js";
import { path } from "./curve_ink.js";
import { measured } from "./measured.js";

const LOW = 15, HIGH = 20100, TOP = 16.5, BOTTOM = -2;
const RATE = 48000; // of the measurement
const PITCHES = Array.from({ length: 161 }, (_, i) => LOW * (HIGH / LOW) ** (i / 160));
const $ = (id) => document.getElementById(id);

export class Measured {
  worst = 0;
  #steps = []; // for each setting: the line and the dots, [Hz, dB]

  static async load() {
    const made = new Measured(), curves = await Curves.load();
    for (const [step, dots] of Object.entries(measured)) {
      curves.set({ rate: RATE, bass: Math.log2(step) / 5, treble: 0 }); // a step of the 32 doubles, a knob goes on
      curves.contour(dots.map(([hz]) => hz)).forEach((db, i) => { made.worst = Math.max(made.worst, Math.abs(db - dots[i][1])); });
      made.#steps.push({ line: curves.contour(PITCHES).map((db, i) => [PITCHES[i], db]), dots });
    }
    $("measured").setAttribute("aria-label", `${made.#steps.length} curves of Contour, and dots for what was measured of a ZO2: no dot is more than ${made.worst.toFixed(2)} dB beside its curve.`);
    new ResizeObserver(() => made.#draw()).observe($("measured"));
    return made;
  }
  #draw() {
    const { width, height } = $("measured").getBoundingClientRect();
    if (!width) return;
    const left = 66, right = width - 16, top = 8, bottom = height - 28;
    const x = (hz) => left + (right - left) * Math.log(hz / LOW) / Math.log(HIGH / LOW);
    const y = (db) => bottom - (bottom - top) * (db - BOTTOM) / (TOP - BOTTOM);
    const text = (at, down, words, anchor) => `<text x="${at.toFixed(1)}" y="${down.toFixed(1)}" text-anchor="${anchor}">${words}</text>`;
    const grid = [15, 10, 5, 0].map((db) => `<path class="grid" d="M${left} ${y(db)}H${right}"/>${text(left - 8, y(db) + 5, `${db ? `+${db}` : 0} dB`, "end")}`);
    for (const [hz, words] of [[20, "20"], [60, "60"], [250, "250"], [1000, "1,000"], [10000, "10,000 Hz"]])
      grid.push(`<path class="grid" d="M${x(hz)} ${top}V${bottom}"/>${text(x(hz), bottom + 21, words, "middle")}`);
    const at = (points) => points.map(([hz, db]) => [x(hz), y(db)]);
    $("measured").setAttribute("viewBox", `0 0 ${width} ${height}`);
    $("measured").innerHTML = grid.join("") + this.#steps.map(({ line, dots }) => `<path class="now" d="${path(at(line))}"/>`
      + at(dots).map(([cx, cy]) => `<circle class="dot" cx="${cx.toFixed(1)}" cy="${cy.toFixed(1)}" r="${width < 560 ? 1.5 : 2.6}"/>`).join("")).join("");
  }
}
