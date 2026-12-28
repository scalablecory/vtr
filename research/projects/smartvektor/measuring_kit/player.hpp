// The part of the page that plays the song: one button for each version, changed while it plays,
// and the same with the names hidden. Everything is in the page, which needs no network. Nothing
// sounds, and no sound device is opened, before a button says "play".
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
  let context = null, playing = false, begun = 0, place = 0, now = 0;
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
    one.gain = context.createGain();
    one.gain.gain.value = 0;
    one.gain.connect(context.destination);
  };
  const where = () => playing
    ? Math.max(0, context.currentTime - begun) % length() : place;
  const stop = () => {
    if (!playing) return;
    place = where();
    playing = false;
    versions.forEach(one => one.source.stop());
  };
  const start = () => {
    begun = context.currentTime + 0.05 - place;
    versions.forEach((one, i) => {
      one.source = context.createBufferSource();
      one.source.buffer = one.buffer;
      one.source.loop = true;
      one.source.connect(one.gain);
      one.gain.gain.cancelScheduledValues(0);
      one.gain.gain.value = i === now ? 1 : 0;
      one.source.start(begun + place, place);
    });
    playing = true;
  };
  // All of them run all the time, so a change is a change of who is heard, within 20 ms.
  const hear = which => {
    now = which;
    if (context) versions.forEach((one, i) => {
      const g = one.gain.gain, t = context.currentTime;
      g.cancelScheduledValues(t);
      g.setValueAtTime(g.value, t);
      g.linearRampToValueAtTime(i === which ? 1 : 0, t + 0.02);
    });
    show();
  };
  const play = make('button', make('p', box), 'Play');
  play.id = 'play';
  play.onclick = async () => {
    if (playing) { stop(); show(); return; }
    if (!context) {
      play.disabled = true;
      play.textContent = 'One moment';
      await new Promise(done => setTimeout(done, 30));
      context = new AudioContext({sampleRate: RATE});
      versions.forEach(read);
      play.disabled = false;
    }
    await context.resume();
    start();
    show();
  };
  const seek = make('input', box);
  Object.assign(seek, {type: 'range', min: 0, max: 1000, value: 0});
  seek.setAttribute('aria-label', 'Place in the song');
  seek.oninput = () => {
    if (!context) { seek.value = 0; return; }
    const again = playing;
    stop();
    place = seek.value / 1000 * length();
    if (again) start();
  };
  setInterval(() => { if (playing) seek.value = 1000 * where() / length(); }, 100);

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
    play.textContent = playing ? 'Stop' : 'Play';
    ask.textContent = order ? 'Show the names' : 'Hide the names';
    names.hidden = !!order;
    buttons.forEach((b, i) => b.setAttribute('aria-pressed', i === now));
    if (order) hidden.forEach((h, i) => h.button.setAttribute('aria-pressed', order[i] === now));
  };
  show();
})();
)js";
} // namespace kit
