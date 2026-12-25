// The page of the connection to break: runs the time of the module (wire/wire.cpp), draws what is
// on its wire and in the client's hands, and takes away what a person clicks. All that decides
// what is sent is in the module.
import { Module } from "./theme-studio/module.js";

const $ = (id) => document.getElementById(id);
const stage = $("stage"), lanes = [$("down"), $("up")]; // to the client, to the server
const file = $("text").textContent;

// As wire.cpp has them.
const hello = 0, helloBack = 1, data = 3; // and 2, an answer
const firstTime = 0, gapTold = 1, tailProbe = 2; // and 3, a timer
const wasSent = 0, arrived = 1, wasLost = 2, ranOut = 3;

const slow = 45; // how many times slower than the connection's own time the packets go
const patience = 2500; // ms: longer than this nobody waits for a timer; its time runs faster

const module = await Module.load("tcp.wasm");
let last = 0, pace = slow, idle = false, running = false, seen = false;
let packets = new Map(); // on the wire: id, { element, row }
let known, reached, counts; // the letters that have come, and how many the program has

const rows = (name) => {
  const count = module.call(name);
  const numbers = new Int32Array(module.bytes(module.call(`${name}_at`), count * 32).buffer);
  return Array.from({ length: count }, (_, i) => numbers.subarray(i * 8, i * 8 + 8));
};
const packetOf = ([id, to, what, why, offset, length, left, takes]) => ({ id, to, what, why, offset, length, left, takes });
const eventOf = ([what, at, id, to, kind, why, offset, length]) => ({ what, at, id, to, kind, why, offset, length });

const say = (words) => { if ($("says").textContent !== words) $("says").textContent = words; };
const many = (n, one) => `${n.toLocaleString("en")} ${one}${n === 1 ? "" : "s"}`;
const seconds = (us) => us < 1e6 ? `${Math.round(us / 1000)} ms` : `${(us / 1e6).toFixed(1)} s`;

function start() {
  for (const { element } of packets.values()) element.remove();
  packets = new Map();
  known = new Uint8Array(file.length);
  reached = 0;
  counts = { destroyed: 0, again: 0, timeouts: 0, sent: 0 }; // the timeouts since an answer came
  $("cut").setAttribute("aria-pressed", "false");
  $("cut").textContent = "Cut the wire";
  stage.classList.remove("cut");
  module.tell("open", file);
  say("The client says hello, and the server answers. Then the file follows.");
  idle = false;
  write();
  look();
  if (!running) requestAnimationFrame(step);
  running = true;
  last = performance.now();
}

function step(now) {
  if (!running) return;
  const passed = Math.min(now - last, 50); // a page in the background does not leap
  last = now;
  if (seen && passed > 0) {
    module.call("advance", Math.max(1, Math.round(passed * 1000 / pace)));
    look();
  }
  requestAnimationFrame(step);
}

// Everything the page shows, from what the module says.
function look() {
  let came = false;
  for (const each of rows("events").map(eventOf)) came = tell(each) || came;
  draw(rows("packets").map(packetOf));
  const received = module.call("received");
  if (received !== reached || came) {
    reached = received;
    write();
  }
  $("window").textContent = many(Math.max(1, Math.floor(module.call("window") / module.call("full"))), "packet");
  $("destroyed").textContent = counts.destroyed;
  $("again-count").textContent = counts.again;
  keepTime();
  if (module.call("gave_up")) {
    running = false;
    say("The server has given the connection up: for too long nobody answered. Start again.");
  } else if (reached === file.length && packets.size === 0) {
    running = false;
    $("pace").textContent = `It took ${seconds(module.call("clock"))} of the connection's time.`;
    const all = `All ${file.length.toLocaleString("en")} letters are there`;
    say(counts.destroyed
      ? `${all}, each in its place. You destroyed ${many(counts.destroyed, "packet")}, and the program at the client never noticed.`
      : `${all}. You destroyed nothing! Start again, and click a packet.`);
  }
}

// While something is on the wire the time is slow. While both ends wait it runs so that the next
// timer comes soon.
function keepTime() {
  const timer = module.call("timer");
  if (packets.size) {
    idle = false;
    pace = slow;
  } else if (!idle) {
    idle = true;
    pace = Math.min(slow, 1000 * patience / Math.max(1, timer));
  }
  const how = pace >= 1.5 ? `${Math.round(pace)} times slower than real` : pace > 0.7 ? "as fast as real"
    : `${Math.round(1 / pace)} times faster than real`;
  $("pace").textContent = idle && timer >= 0
    ? `Nothing is on the wire. The server waits ${seconds(timer)} more. Time: ${how}.` : `Time: ${how}.`;
}

// What happened, in words; true when letters came.
function tell({ what, id, kind, why, to, offset, length }) {
  if (what === ranOut) {
    counts.timeouts += 1;
    say(counts.timeouts === 1
      ? "No answer came for so long that the server gives the packets up for lost. It begins again with the oldest, slowly."
      : "Still no answer. The server tries once more, and each time it waits twice as long as before.");
  } else if (what === wasLost) {
    counts.destroyed += 1;
    if (!packets.has(id)) fall(show({ id, to, what: kind, why, offset, length, left: 1, takes: 1 }));
    if (stage.matches(".cut")) return false; // the words about that are said
    say(kind !== data ? "That was only an answer. The next one says it all again, so nothing has to be repeated."
      : offset < reached ? "That one was a copy of what the client has already."
        : "Gone. Nobody tells the server. It only sees which bytes the client answers for.");
  } else if (what === wasSent && kind === data && why !== firstTime) {
    counts.again += 1;
    if (why === gapTold) say("The client's answers tell which bytes it has. So the server sends the missing ones again, and only those, long before a timer runs out.");
    if (why === tailProbe) say("Nothing follows the last packet that could show it missing. So after a short silence the server sends it again, to find out.");
  } else if (what === wasSent && kind === data) {
    if (++counts.sent === 1) say("Here comes the file, a piece in each packet. Click one!");
  } else if (what === arrived && to === 1 && counts.timeouts) {
    counts.timeouts = 0;
    say("An answer! The server goes on, but carefully: it sends a few packets, and more with each answer.");
  } else if (what === arrived && kind === data) {
    known.fill(1, offset, offset + length);
    return true;
  }
  return false;
}

function draw(now) {
  const on = new Set();
  let waiting = 0;
  for (const row of now) {
    on.add(row.id);
    if (row.left > row.takes) { // it waits for its turn to be put on the wire
      waiting += row.to === 0;
      continue;
    }
    const packet = packets.get(row.id) ?? show(row);
    packets.set(row.id, packet);
    packet.row = row;
    put(packet);
  }
  for (const [id, { element }] of packets)
    if (!on.has(id)) {
      packets.delete(id);
      if (!element.matches(".falling")) element.remove();
    }
  $("waiting").textContent = waiting ? `${many(waiting, "packet")} to go` : "";
}

function show(row) {
  const element = document.createElement("div");
  element.className = "packet";
  if (row.what === data && row.why !== firstTime) element.classList.add("second");
  element.textContent = row.what === data ? file.slice(row.offset, row.offset + 90).replace(/\s+/g, " ")
    : row.what === hello ? "hello?" : row.what === helloBack ? "hello!" : `have ${row.length.toLocaleString("en")}`;
  element.addEventListener("pointerdown", (event) => { event.preventDefault(); take(row.id); });
  lanes[row.to].append(element);
  const packet = { element, row };
  put(packet);
  return packet;
}

// Where a packet is. It is as long as the time that it takes to be put on the wire.
function put({ element, row: { what, to, left, takes } }) {
  const flight = 50_000, wide = stage.clientWidth;
  const long = what === data ? Math.max(wide * (takes - flight) / takes, 30) : Math.max(wide * 0.06, 26);
  const at = takes === 1 ? 0 : (1 - left / takes) * (wide + long) - long; // 1: lost at once
  element.style.width = `${long}px`;
  element.style.transform = `translateX(${to === 0 ? at : wide - long - at}px)`;
}

function fall({ element }) {
  element.classList.add("falling");
  element.addEventListener("animationend", () => element.remove());
}

function take(id) {
  const packet = packets.get(id);
  if (!running || !packet || !module.call("take", id)) return;
  fall(packet);
  look();
}

// The file as the client has it: a letter is read, or here behind a gap, or in the gap.
function write() {
  const has = module.ask("text_from", "", 0); // compared, not believed
  $("lost").textContent = [...has].filter((letter, i) => letter !== file[i]).length;
  let end = file.length;
  while (end > reached && !known[end - 1]) end -= 1; // the last letter that has come
  const kind = (i) => i < reached ? "read" : known[i] ? "held" : i < end ? "hole" : "none";
  const runs = [];
  for (let i = 0, to; i < file.length; i = to) {
    const span = document.createElement("span");
    span.className = kind(i);
    for (to = i + 1; to < file.length && kind(to) === span.className;) to += 1;
    span.textContent = file.slice(i, to);
    runs.push(span);
  }
  const box = $("text"), code = box.firstElementChild;
  code.replaceChildren(...runs);
  const next = code.querySelector(".hole, .none");
  if (next && box.scrollHeight > box.clientHeight + 1)
    box.scrollTop += next.getBoundingClientRect().top - box.getBoundingClientRect().top - box.clientHeight / 2;
}

$("without").hidden = true;
for (const id of ["stage", "controls", "counts"]) $(id).hidden = false;
$("again").addEventListener("click", start);
$("lose").addEventListener("click", () => {
  const first = [...packets.values()].map(({ row }) => row).filter(({ what, to }) => to === 0 && what === data);
  if (first.length) take(first.reduce((a, b) => (a.left < b.left ? a : b)).id);
});
$("cut").addEventListener("click", () => {
  if (!running) return;
  const cut = $("cut").getAttribute("aria-pressed") !== "true";
  $("cut").setAttribute("aria-pressed", String(cut));
  $("cut").textContent = cut ? "Mend the wire" : "Cut the wire";
  stage.classList.toggle("cut", cut);
  if (cut) for (const packet of packets.values()) fall(packet);
  module.call("set_cut", Number(cut));
  look();
  say(cut ? "Cut. All that was on the wire is gone, and neither end knows."
    : "Mended. Neither end knows that either, until the server tries again.");
});
new IntersectionObserver((all) => { seen = all.at(-1).isIntersecting; }).observe(stage);
start();
