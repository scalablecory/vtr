// The part of the page that plays the song: one button for each version, changed while it plays,
// and the same with the names hidden. Everything is in the page, which needs no network. Nothing
// sounds, and no sound device is opened, before a button says "play".
//
// The headphones are straight in the computer's output then, and its volume may be at its end. So
// it begins 30 dB below the song's own level each time the page is opened, a slider of the page
// alone changes that, and every rise takes its time: Play, another place, and the slider too.
#pragma once

namespace kit {
inline constexpr const char* player_style = R"css(
#listen button{font:inherit;padding:.5em 1em;margin:0 .4em .5em 0;border:1px solid #888;
border-radius:6px;background:#fff;color:inherit;cursor:pointer;min-height:44px}
#listen button[aria-pressed=true]{background:#0b6bcb;border-color:#0b6bcb;color:#fff}
#listen button:disabled{opacity:.5;cursor:default}
#listen input[type=range]{width:100%;height:32px}
#listen .hidden-one{display:inline-block;margin:0 1em .5em 0}
#listen .hidden-one button{margin-right:.4em;min-width:44px}
#listen select{font:inherit;min-height:44px}
#said{min-height:3em}
)css";

// Finds the versions in `<script type="text/plain" class="version" data-name="...">`, each 16-bit
// stereo at 48 kHz in base64.
inline constexpr const char* player_script = R"js(
(() => {
  const RATE = 48000, box = document.getElementById('listen');
  const versions = [...document.querySelectorAll('script.version')].map(from => ({
    name: from.dataset.name, letters: from }));
  if (!box || !versions.length) return;
  const make = (what, into, text) => {
    const made = document.createElement(what);
    if (text) made.textContent = text;
    into.append(made);
    return made;
  };
  // `run` is what sounds, and the only thing that does: its sources, one for each version, each
  // with a gain, and one gain behind all of them, by which it begins and ends. Behind that is
  // `level`, the only one between it and the computer's output. `opening`: the sound device is,
  // and nothing can be pressed twice.
  let context = null, level = null, run = null, opening = false, place = 0, now = 0;
  const RAMP = 0.03, RISE = 1.5, FIRST = -30; // seconds, seconds, dB
  // A gain that never jumps, and knows itself where it is: not every browser says so in a ramp.
  const sliding = (value, into) => {
    const node = context.createGain(), g = node.gain;
    let from = value, to = value, since = 0, takes = RAMP;
    g.value = value;
    node.connect(into);
    const slide = (goal, when = context.currentTime, seconds = RAMP) => {
      const t = context.currentTime;
      from += (to - from) * Math.min(1, Math.max(0, (t - since) / takes));
      to = goal;
      since = when;
      takes = seconds;
      g.cancelScheduledValues(t);
      g.setValueAtTime(from, t);
      if (when > t) g.setValueAtTime(from, when);
      g.linearRampToValueAtTime(goal, when + seconds);
    };
    const at = () => from + (to - from) *
      Math.min(1, Math.max(0, (context.currentTime - since) / takes));
    return {node, slide, at};
  };
  const length = () => versions[0].buffer.duration;
  const read = one => {
    const raw = atob(one.letters.textContent.trim()), frames = raw.length >> 2;
    one.buffer = context.createBuffer(2, frames, RATE);
    for (let c = 0; c < 2; ++c) {
      const to = one.buffer.getChannelData(c);
      for (let i = 0; i < frames; ++i) {
        const at = 4 * i + 2 * c, v = raw.charCodeAt(at) | raw.charCodeAt(at + 1) << 8;
        to[i] = (v > 32767 ? v - 65536 : v) / 32768;
      }
    }
    one.letters.textContent = '';
  };
  const where = () => run
    ? Math.max(0, context.currentTime - run.begun) % length() : place;
  const stop = () => {
    if (!run) return;
    place = where();
    run.all.slide(0);
    run.sources.forEach(one => one.stop(context.currentTime + RAMP + 0.01));
    run = null;
  };
  // When another one still fades out, this one begins after it.
  const start = () => {
    stop();
    const when = context.currentTime + 0.05, all = sliding(0, level.node);
    run = {all, begun: when - place, forms: versions.map((_, i) =>
      sliding(i === now ? 1 : 0, all.node))};
    run.sources = versions.map((one, i) => {
      const source = context.createBufferSource();
      source.buffer = one.buffer;
      source.loop = true;
      source.connect(run.forms[i].node);
      source.start(when, place);
      return source;
    });
    all.slide(1, when, RISE);
  };
  // All of them run all the time, so a change is a change of who is heard.
  const hear = which => {
    now = which;
    if (run) run.forms.forEach((one, i) => one.slide(i === which ? 1 : 0));
    show();
  };
  const play = make('button', make('p', box), 'Play');
  play.id = 'play';
  play.onclick = async () => {
    if (opening) return;
    if (run) { stop(); show(); return; }
    opening = true;
    show();
    try {
      await new Promise(done => setTimeout(done, 30));
      if (!context) {
        const made = new AudioContext({sampleRate: RATE});
        context = made;
        level = sliding(wanted(), context.destination);
        versions.forEach(read);
      }
      await context.resume();
      start();
    } catch (error) {
      said.textContent = 'This browser cannot play it: ' + error.message;
    } finally {
      opening = false;
      show();
    }
  };
  // The page's own level. Up it goes slowly, wherever the slider was put; down at once.
  const loud = make('p', box);
  loud.id = 'loud';
  const says = make('label', loud), volume = make('input', loud);
  Object.assign(volume, {type: 'range', min: -60, max: 0, step: 1, value: FIRST, id: 'volume'});
  volume.autocomplete = 'off'; // or a browser puts it back where it was, after a reload
  says.htmlFor = 'volume';
  const wanted = () => Math.pow(10, volume.value / 20);
  volume.oninput = () => {
    says.textContent = `Volume of this page: ${volume.value} dB`;
    if (level) level.slide(wanted(), context.currentTime, wanted() > level.at() ? RISE : RAMP);
  };
  volume.oninput();
  // Back to this page from another: as if it was opened.
  addEventListener('pageshow', event => {
    if (!event.persisted) return;
    stop();
    volume.value = FIRST;
    volume.oninput();
    show();
  });
  make('label', box, 'Place in the song').htmlFor = 'place';
  const seek = make('input', box);
  Object.assign(seek, {type: 'range', min: 0, max: 1000, value: 0, id: 'place'});
  seek.autocomplete = 'off';
  seek.oninput = () => {
    if (!context || opening) { seek.value = 0; return; }
    const again = !!run;
    stop();
    place = seek.value / 1000 * length();
    if (again) start();
  };
  setInterval(() => { if (run) seek.value = 1000 * where() / length(); }, 100);

  const names = make('p', box);
  names.id = 'names';
  const buttons = versions.map((one, i) => {
    const made = make('button', names, one.name);
    made.onclick = () => hear(i);
    return made;
  });

  const quiz = make('div', box);
  const ask = make('button', make('p', quiz), 'Hide the names');
  ask.id = 'hide';
  const row = make('div', quiz), said = make('p', quiz);
  said.id = 'said';
  said.setAttribute('role', 'status');
  let order = null, rounds = 0, right = 0;
  const shuffled = () => {
    const all = versions.map((_, i) => i);
    for (let i = all.length - 1; i > 0; --i) {
      const j = crypto.getRandomValues(new Uint32Array(1))[0] % (i + 1);
      [all[i], all[j]] = [all[j], all[i]];
    }
    return all;
  };
  let hidden = [];
  const hide = () => {
    order = shuffled();
    row.replaceChildren();
    hidden = order.map((which, i) => {
      const one = make('span', row);
      one.className = 'hidden-one';
      const button = make('button', one, String(i + 1)), guess = make('select', one);
      button.onclick = () => hear(which);
      guess.setAttribute('aria-label', 'Which is ' + (i + 1));
      make('option', guess, 'which?').value = '';
      versions.forEach((v, k) => make('option', guess, v.name).value = k);
      return {button, guess};
    });
    const check = make('button', row, 'Tell me');
    check.id = 'check';
    check.onclick = () => {
      if (hidden.some(h => h.guess.value === '')) {
        said.textContent = 'Say of each one which it is. A guess is allowed.';
        return;
      }
      const good = order.filter((which, i) => +hidden[i].guess.value === which).length;
      rounds += 1;
      right += good;
      said.textContent = `This time ${good} of ${order.length} were right: ` +
        order.map((which, i) => `${i + 1} was ${versions[which].name}`).join(', ') +
        `. In ${rounds} ${rounds === 1 ? 'round' : 'rounds'}: ${right} of ` +
        `${rounds * order.length}. Somebody who only guesses gets about ${rounds}.`;
      check.disabled = true;
    };
    said.textContent = '';
    hear(order[0]);
  };
  ask.onclick = () => {
    if (order) { order = null; row.replaceChildren(); said.textContent = ''; show(); }
    else hide();
  };
  const show = () => {
    play.disabled = opening;
    play.textContent = opening ? 'One moment' : run ? 'Stop' : 'Play';
    ask.textContent = order ? 'Show the names' : 'Hide the names';
    names.hidden = !!order;
    buttons.forEach((b, i) => b.setAttribute('aria-pressed', i === now));
    if (order) hidden.forEach((h, i) => h.button.setAttribute('aria-pressed', order[i] === now));
  };
  show();
})();
)js";
} // namespace kit
