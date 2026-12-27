// The things that wear the theme: a form, a page to read, a chart, a dashboard. Their parts are
// pictures of controls and do nothing but be chosen, so each says which roles it shows, the one
// that a click means first.

// An element with its classes, attributes and children; text is only ever text.
export function make(kind, settings = {}, ...children) {
  const out = document.createElement(kind);
  for (const [name, value] of Object.entries(settings)) out.setAttribute(name, value);
  out.append(...children);
  return out;
}

const part = (look, roles, ...children) =>
  make("span", { class: `part ${look}`, "data-roles": roles }, ...children);
const block = (look, ...children) => make("div", { class: look }, ...children);
// A surface: a click on its empty places chooses it. The keyboard has the buttons at the top.
const surface = (look, role, ...children) =>
  make("div", { class: look, "data-surface": role }, ...children);

const accent = "accent on-accent accent-hover accent-active";
const second = "second on-second second-hover second-active";
const danger = "danger on-danger danger-hover danger-active";

const form = () => [
  // In two halves, which a wide and low preview has beside each other. What has the third color
  // keeps its room in a theme of two.
  surface("card halves", "surface",
    block("", part("title", "text", make("h3", {}, "Invite your team")),
    part("third-tag", "third on-third third-hover third-active", "Team plan"),
    part("soft", "text-soft", "They get a link by mail."),
    block("label", "Name"),
    part("box focused hint-text", "raised outline text-faint focus", "As it should appear"),
    block("label", "Mail"),
    part("box wrong", "raised outline text", "ada@example"),
    part("wrong-text", "danger-text", "This address has no ending.")),
    block("", block("row", part("btn accent", accent, "Send invite"), part("btn second", second, "Add one"),
      part("btn danger", danger, "Remove"), part("btn disabled", "disabled border", "Resend")),
    block("row", part("tag success", "success-tint success-text", "\u2713 Joined"),
      part("tag warning", "warning-tint warning-text", "! Expires soon"),
      part("tag danger", "danger-tint danger-text", "\u2715 Bounced"),
      part("tag info", "info-tint info-text", "i Sent")),
    block("row", part("tag full success", "success on-success", "12 joined"),
      part("tag full warning", "warning on-warning", "3 expire"),
      part("tag full danger", "danger on-danger", "1 lost"),
      part("tag full info", "info on-info", "4 sent")),
    part("aside", "accent-tint accent-text", "Three seats are left on this plan."))),
];

const reading = () => [
  surface("card halves", "surface",
    block("", part("second-text", "second-text", "Field notes"),
    part("title", "text", make("h3", {}, "The river in spring")),
    part("faint", "text-faint", "14 March, six minutes to read"),
    make("p", { class: "prose" }, "The ice went on Tuesday. The first grebes are back, two weeks before ",
      part("link", "accent-text", "last year\u2019s count"), "."),
    part("divider", "border"),
    part("soft", "text-soft", "The water is measured at eight.")),
    block("",
    part("aside", "accent-tint accent-text", "The east path is closed."),
    block("row", part("tag second", "second-tint second-text", "River"),
      part("tag second", "second-tint second-text", "Birds"),
      part("tag third", "third-tint third-text", "Spring")),
    surface("menu", "raised", part("entry", "text", "Save for later"),
      part("entry soft", "text-soft", "Send to a friend"),
      part("entry off-text", "disabled", "Print")),
    block("row", part("btn accent", accent, "Read on"), part("btn second", second, "Follow")))),
];

// Made-up numbers: trips a month, in thousands. The order of the names is the order of the
// colors, so that a name keeps its color whatever the number of lines.
const months = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"];
const trips = [
  ["Metro", 62, 64, 66, 65, 68, 66, 60, 58, 69, 72, 73, 70],
  ["Bus", 48, 47, 49, 50, 49, 47, 42, 41, 50, 52, 53, 51],
  ["Bicycle", 9, 11, 18, 27, 36, 43, 47, 46, 38, 26, 15, 10],
  ["Tram", 31, 31, 32, 33, 33, 32, 29, 28, 34, 35, 36, 35],
  ["Ferry", 4, 4, 7, 12, 18, 24, 31, 33, 22, 12, 6, 4],
  ["Train", 38, 39, 41, 42, 44, 45, 52, 53, 45, 43, 41, 44],
  ["On foot", 20, 21, 24, 26, 27, 28, 25, 24, 27, 26, 23, 21],
  ["Taxi", 14, 13, 13, 12, 12, 13, 16, 17, 14, 13, 14, 18],
];
const high = 214, left = 26, top = 10, bottom = 188, most = 80;
const y = (value) => bottom - (bottom - top) * value / most;

function drawn(kind, settings, ...children) {
  const out = document.createElementNS("http://www.w3.org/2000/svg", kind);
  for (const [name, value] of Object.entries(settings)) out.setAttribute(name, value);
  out.append(...children);
  return out;
}

const chart = () => [
  surface("card", "surface",
    part("title", "text", make("h3", {}, "Trips a month")),
    part("soft", "text-soft", "In thousands. The numbers are made up."),
    block("chart")),
];

// A dashboard: the chart's colors as thin bars, and lines close together. A color of the chart is
// made to be told apart from the others, not to be read, so the words are in the theme's text
// colors, and the color stands beside them. Each lane says when that part was at work, in
// hundredths of the hour.
const lanes = [
  ["Web", [0, 8], [11, 30], [34, 71], [76, 100]], ["Database", [4, 26], [36, 38], [41, 66], [80, 100]],
  ["Mail", [18, 21], [47, 52], [73, 75]], ["Search", [12, 24], [43, 45], [58, 69], [88, 91]],
  ["Payments", [27, 29], [61, 64], [93, 100]], ["Login", [2, 5], [33, 36], [70, 74], [95, 97]],
  ["Files", [20, 40], [55, 57], [82, 90]], ["Backup", [50, 78]],
];
const events = [
  // Each fits in a line of the narrowest telephone.
  ["09:42", "Newsletter", "accent-text", "\u25cf sending"], ["09:41", "Payment", "danger-text", "\u2715 refused"],
  ["09:40", "Order 2041", "success-text", "\u2713 paid"], ["09:38", "Search", "warning-text", "! slow"],
  ["09:37", "Ada", "text-soft", "signed in"], ["09:35", "Order 2040", "success-text", "\u2713 paid"],
  ["09:31", "48 photos", "text-soft", "resized"], ["09:30", "Order 2039", "success-text", "\u2713 sent"],
  ["09:26", "Ben", "text-soft", "signed in"], ["09:24", "Mail to Eve", "danger-text", "\u2715 returned"],
  ["09:20", "Order 2038", "success-text", "\u2713 sent"], ["09:17", "310 prices", "text-soft", "updated"],
  ["09:12", "Eve", "text-soft", "signed in"], ["09:08", "Backup", "warning-text", "! late"],
  ["09:05", "Order 2037", "success-text", "\u2713 sent"], ["09:01", "Shop", "text-soft", "opened"],
];
const dashboard = () => [
  surface("card board", "surface",
    block("board-head", part("title", "text", make("h3", {}, "The last hour")), part("soft", "text-soft", "Numbers are made up.")),
    block("lanes"),
    // The first is still going on: one part, on a tint.
    block("events", ...events.map(([when, what, role, end], i) => i === 0
      ? part("event going", "accent-tint accent-text", ...[when, what, end].flatMap((each) => [make("span", {}, each), " "]))
      : block("event", part("", "text-faint", when), part("", "text", what), part("", role, end))))),
];

// Shows as many lines of each dashboard as there is height for: its preview is as high as the
// highest of the others, and is never the highest itself.
export function fitEvents(root) {
  for (const place of root.querySelectorAll(".events")) {
    for (const each of place.children) each.hidden = false;
    const end = place.getBoundingClientRect().bottom + 0.5;
    const over = [...place.children].filter((each) => each.getBoundingClientRect().bottom > end);
    for (const each of over) each.hidden = true;
  }
}

function drawLanes(root, members) {
  for (const place of root.querySelectorAll(".lanes"))
    place.replaceChildren(...lanes.slice(0, members).map(([name, ...bars], i) => {
      const color = (each) => { each.style.background = `var(--series-${i})`; return each; };
      return block("lane", make("small", {}, String(i + 1)), color(make("i")), make("span", {}, name),
        block("bars", ...bars.map(([from, to]) => {
          const bar = color(make("b"));
          bar.style.left = `${from}%`;
          bar.style.width = `${to - from}%`;
          return bar;
        })));
    }));
}

// Draws `members` lines in every chart, which is `wide` for a height of 214, and as many lanes in
// every dashboard. The chart's legend has the
// values of the month under the pointer, or that the arrow keys chose, so that no value is read
// off a color.
export function drawCharts(root, members, wide) {
  drawLanes(root, members);
  const right = wide - 8;
  const x = (month) => left + (right - left) * month / (months.length - 1);
  for (const place of root.querySelectorAll(".chart")) {
    const shown = trips.slice(0, members);
    const grid = [0, 20, 40, 60, 80].flatMap((value) => [
      drawn("line", { class: "grid", x1: left, x2: right, y1: y(value), y2: y(value) }),
      drawn("text", { x: left - 6, y: y(value) + 4, "text-anchor": "end" }, String(value)),
    ]);
    const names = [0, 3, 6, 9, 11].map((month) =>
      drawn("text", { x: x(month), y: bottom + 18, "text-anchor": month === 11 ? "end" : "middle" }, months[month]));
    const cross = drawn("line", { class: "cross", y1: top, y2: bottom });
    const lines = shown.map(([, ...values], i) => {
      const line = drawn("polyline", { class: "line-of", points: values.map((v, m) => `${x(m)},${y(v)}`).join(" ") });
      line.style.stroke = `var(--series-${i})`;
      return line;
    });
    const dots = shown.map((_, i) => {
      const dot = drawn("circle", { r: 4.5 });
      dot.style.fill = `var(--series-${i})`;
      return dot;
    });
    const values = shown.map(() => make("b"));
    const legend = make("ul", { class: "legend" }, ...shown.map(([name], i) => {
      const patch = make("i");
      patch.style.background = `var(--series-${i})`;
      // The number is the one by which a note names the color.
      return make("li", {}, make("small", {}, String(i + 1)), patch, name, values[i]);
    }));
    // The other lines have their room, so that nothing moves when they come.
    legend.append(...trips.slice(members).map(([name]) => make("li", { class: "away" }, name)));
    const when = make("p", { class: "faint" });
    const plot = drawn("svg", { class: "plot", viewBox: `0 0 ${wide} ${high}`, role: "slider", tabindex: "0",
      "aria-label": "Month", "aria-valuemin": "1", "aria-valuemax": String(months.length) },
      ...grid, ...names, cross, ...lines, ...dots);
    let now = 0;
    const look = (month) => {
      now = Math.min(months.length - 1, Math.max(0, month));
      cross.setAttribute("x1", x(now));
      cross.setAttribute("x2", x(now));
      shown.forEach(([, ...each], i) => {
        dots[i].setAttribute("cx", x(now));
        dots[i].setAttribute("cy", y(each[now]));
        values[i].textContent = each[now];
      });
      when.textContent = months[now];
      plot.setAttribute("aria-valuenow", now + 1);
      plot.setAttribute("aria-valuetext", `${months[now]}: ${shown.map((each) => `${each[0]} ${each[now + 1]}`).join(", ")}`);
    };
    plot.onpointermove = (event) => {
      const box = plot.getBoundingClientRect();
      const at = (event.clientX - box.left) / box.width * wide;
      look(Math.round((at - left) / (right - left) * (months.length - 1)));
    };
    plot.onkeydown = (event) => {
      const step = { ArrowLeft: -1, ArrowDown: -1, ArrowRight: 1, ArrowUp: 1 }[event.key];
      if (!step) return;
      event.preventDefault();
      look(now + step);
    };
    place.replaceChildren(plot, when, legend);
    look(months.length - 1);
  }
}

const views = { form, reading, chart, dashboard };

// The two previews: light and dark, each with all the views.
export function makePreviews(place, words) {
  const forms = [0, 1].map((dark) => {
    const level = (role) => make("button", { type: "button", class: "level", "data-roles": role, "aria-pressed": false }, words.get(role));
    const out = make("section", { class: "shown", "data-form": dark, "data-surface": "ground", "aria-label": dark ? "Dark" : "Light" },
      make("div", { class: "head" }, make("b", {}, dark ? "Dark" : "Light", make("small")),
        make("div", { class: "levels" }, level("ground"), level("surface"), level("raised"))));
    for (const [name, build] of Object.entries(views)) {
      const view = make("div", { class: "view", "data-view": name });
      view.append(...build());
      // One stop for the Tab key in each view; the arrow keys go from part to part.
      [...view.querySelectorAll(".part")].forEach((each, i) => {
        each.setAttribute("role", "button");
        each.setAttribute("aria-pressed", false);
        each.tabIndex = i === 0 ? 0 : -1;
        const what = words.get(each.dataset.roles.split(" ")[0]);
        const says = each.textContent.trim();
        each.setAttribute("aria-label", says ? `${says}: ${what}` : what);
      });
      out.append(view);
    }
    return out;
  });
  place.replaceChildren(...forms);
  return forms;
}
