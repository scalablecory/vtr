// The part of the page that plays the song: one button for each version, changed while it plays,
// and the same with the names hidden. Everything is in the page, which needs no network. Nothing
// sounds, and no sound device is opened, before a button says "play".
//
// The headphones are straight in the computer's output then, and its volume may be at its end. So
// it begins 30 dB below the song's own level each time the page is opened, and a slider of the page
// alone changes that. Whatever gets louder does so by 8 dB a second, so that one can still react:
// the slider, wherever a click or a swipe put it; Play and another place, from 24 dB down; and a
// form that is louder as a whole than the one before. What gets softer does so at once.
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

// Finds the versions in `<script type="text/plain" class="version" data-name="..."
// data-loud="...">`, each 16-bit stereo at 48 kHz in base64; `loud` is how loud it is as a whole,
// dB. The controls go into `#player`, which a page that a browser has saved has already.
inline constexpr const char* player_script = R"js(
(() => {
  const RATE = 48000, box = document.getElementById('player');
  const versions = [...document.querySelectorAll('script.version')].map(from => ({
    name: from.dataset.name, loud: Number(from.dataset.loud) || 0, letters: from }));
  if (!box || !versions.length) return;
  box.replaceChildren();
  const make = (what, into, text) => {
    const made = document.createElement(what);
    if (text) made.textContent = text;
    into.append(made);
    return made;
  };
  // `run` is what sounds, and the only thing that does: its sources, one for each version, each
  // with a gain, and one gain behind all of them, by which it begins and ends. Behind that is
  // `level`, the only one between it and the computer's output. `opening`: the sound device is,
  // and nothing can be pressed twice. `broken`: not all of the page is there.
  let context = null, level = null, run = null, opening = false, broken = false;
  let place = 0, now = 0;
  const RAMP = 0.03, RISE = 8; // seconds; dB a second
  const gain = db => Math.pow(10, db / 20);
  const FIRST = -30, FLOOR = gain(-24); // dB; where Play begins, below the page's level
  // A gain that never jumps, and knows itself where it is: not every browser says so in a ramp.
  const sliding = (value, into) => {
    const node = context.createGain(), g = node.gain;
    let points = [[0, value]]; // seconds, value, and whether it goes there evenly in dB
    g.value = value;
    node.connect(into);
    const at = () => {
      const t = context.currentTime;
      let last = points[0];
      for (const next of points) {
        const part = (t - last[0]) / (next[0] - last[0]);
        if (next[0] > t)
          return next[2] ? last[1] * Math.pow(next[1] / last[1], part)
            : last[1] + (next[1] - last[1]) * part;
        last = next;
      }
      return last[1];
    };
    // From `when` on: to `begins` at once, and from there up to `goal` slowly.
    const slide = (goal, begins = goal, when = context.currentTime) => {
      const t = context.currentTime;
      points = [[t, at()]];
      if (when > t) points.push([when, points[0][1]]);
      points.push([when + RAMP, begins]);
      if (begins < goal)
        points.push([when + RAMP + 20 * Math.log10(goal / begins) / RISE, goal, true]);
      g.cancelScheduledValues(t);
      g.setValueAtTime(points[0][1], t);
      for (const [time, value, even] of points.slice(1))
        if (even) g.exponentialRampToValueAtTime(value, time);
        else g.linearRampToValueAtTime(value, time);
    };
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
    all.slide(1, FLOOR, when);
  };
  // All of them run all the time, so a change is a change of who is heard. A form that is louder
  // as a whole begins as loud as what was heard, which may be the end of several.
  const hear = which => {
    if (run) {
      const as_loud = Math.max(...run.forms.map((one, i) =>
        one.at() * gain(versions[i].loud - versions[which].loud)));
      run.forms.forEach((one, i) =>
        i === which ? one.slide(1, Math.min(1, Math.max(0.001, as_loud))) : one.slide(0));
    }
    now = which;
    show();
  };
  // Another sound device may be under it now, or somebody comes back to the page: silence at once,
  // and as if the page was opened anew. The context may stand still, so nothing can fade.
  const halt = () => {
    if (run) {
      place = where();
      run.all.node.disconnect();
      run.sources.forEach(one => one.stop());
      run = null;
    }
    volume.value = FIRST;
    if (level) {
      level.node.disconnect();
      level = sliding(gain(FIRST), context.destination);
    }
    volume.oninput();
    show();
  };
  const play = make('button', make('p', box), 'Play');
  play.id = 'play';
  play.onclick = async () => {
    if (opening || broken) return;
    if (run) { stop(); show(); return; }
    opening = true;
    show();
    try {
      await new Promise(done => setTimeout(done, 30));
      if (!context) {
        context = new AudioContext({sampleRate: RATE});
        context.onstatechange = () => { if (run && context.state !== 'running') halt(); };
        level = sliding(gain(FIRST), context.destination);
        volume.oninput();
        broken = true;
        versions.forEach(read);
        broken = false;
      }
      await context.resume();
      start();
    } catch (error) {
      said.textContent = 'It cannot be played: ' + error.message;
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
  volume.oninput = () => {
    const wanted = gain(volume.value);
    says.textContent = `Volume of this page: ${volume.value} dB`;
    if (level) level.slide(wanted, Math.min(wanted, level.at()));
  };
  // These mean the page more often than the slider.
  volume.onkeydown = event => {
    if (['End', 'Home', 'PageUp', 'PageDown'].includes(event.key)) event.preventDefault();
  };
  volume.oninput();
  addEventListener('pageshow', event => { if (event.persisted) halt(); });
  // Not every browser has it for a page from the disk.
  navigator.mediaDevices?.addEventListener('devicechange', halt);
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
    play.disabled = opening || broken;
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
