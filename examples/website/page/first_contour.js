// Contour's picture on the first page: its curve in the bass as the knob is set, beside a simple
// boost as strong as it at 60 Hz, thin lines for the knob's other settings, and the way of the
// peak through them. The numbers are the library's (contour_chart.js, `Curves`), as on Contour's
// own page.
import { BOOST_HZ, Curves, decibels, pitch } from "./contour_chart.js";
import { Ink, path } from "./curve_ink.js";

const $ = (id) => document.getElementById(id);
const RATE = 48000;
const LOW = 20, HIGH = 1000, TOP = 16.5, BOTTOM = -1.5; // Hz and dB: the bass, and up to the voices
const PITCHES = Array.from({ length: 161 }, (_, i) => LOW * (HIGH / LOW) ** (i / 160));

export async function draw() {
  const curves = await Curves.load(), knob = $("bass"), svg = $("curves");
  const at = (bass) => {
    curves.set({ rate: RATE, treble: 0, bass });
    return { bass, top: curves.top(), line: curves.contour(PITCHES) };
  };
  const all = Array.from({ length: 51 }, (_, i) => at(i / 50)).filter(({ top }) => top);
  let still = {}; // { width, height, drawn }

  function show() {
    const { width, height } = svg.getBoundingClientRect();
    if (!width) return;
    const now = at(Number(knob.value)), boost = curves.boost(PITCHES), [stands] = curves.boost([BOOST_HZ]);
    const x = (hz) => 1 + (width - 2) * Math.log(hz / LOW) / Math.log(HIGH / LOW);
    const floor = height - 26, y = (db) => floor * (TOP - db) / (TOP - BOTTOM);
    const line = (heights) => heights.map((db, i) => [x(PITCHES[i]), y(db)]);
    // In the order in which they lie on each other; what the knob does not change comes first.
    if (still.width !== width || still.height !== height) {
      const others = all.filter(({ bass }) => Math.round(bass * 50) % 5 === 0).map((each) => ["other", line(each.line)]);
      still = { width, height, drawn: [...others, ["goes", all.map(({ top }) => [x(top.hz), y(top.db)])]] };
    }
    const drawn = [...still.drawn, ["simple", line(boost)], ["ours", line(now.line)]];
    const text = (hz, down, words, anchor = "middle") => `<text x="${x(hz).toFixed(1)}" y="${down.toFixed(1)}" text-anchor="${anchor}">${words}</text>`;
    const dot = (name, { hz, db }) => `<circle class="${name}" cx="${x(hz).toFixed(1)}" cy="${y(db).toFixed(1)}" r="7"/>`;
    for (const each of [svg, $("level")]) each.setAttribute("viewBox", `0 0 ${width} ${height}`);
    $("level").innerHTML = `<path d="M0 ${y(0)}H${width}"/>`;
    svg.innerHTML = `<g class="curved">${drawn.map(([name, points]) => `<path class="${name}" d="${path(points)}"/>`).join("")}</g>`
      + (now.top ? dot("simple", { hz: BOOST_HZ, db: stands }) + dot("ours", now.top) : "")
      + text(LOW, height - 6, width > 440 ? "deepest notes" : "deepest", "start") + text(140, height - 6, "warmth") + text(HIGH, height - 6, "voices", "end");
    const layers = drawn.map(([name, points]) => ({ of: svg.querySelector(`.${name}`), lines: [points] })), over = layers.pop();
    ink.show({
      clip: { left: 0, top: 0, right: width, bottom: height }, grid: [{ of: $("level").firstChild, down: y(0) }],
      middle: layers, over: { of: over.of, line: over.lines[0] }, stays: still.drawn.length,
    });
    const says = now.top ? `${decibels(now.top.db)} dB at ${pitch(now.top.hz)}` : "none";
    $("bass-says").textContent = says;
    knob.setAttribute("aria-valuetext", says);
    svg.setAttribute("aria-label", "How much louder each pitch gets. "
      + (now.top ? `Contour's peak is ${says}, the simple boost's ${decibels(stands)} dB at ${pitch(BOOST_HZ)}.` : "The bass is not raised."));
  }
  const ink = await Ink.load(svg, show); // which draws the curves, or leaves them to the SVG
  knob.addEventListener("input", show);
  $("bass-picture").hidden = false;
  new ResizeObserver(show).observe(svg);
  show();
}
