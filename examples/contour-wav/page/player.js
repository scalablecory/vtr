// Contour in the browser's audio thread: an AudioWorklet that runs the module contour_live.wasm
// (live_module.cpp) on what the page plays.
//
//   new AudioWorkletNode(context, "contour", { channelCount, channelCountMode: "explicit",
//     processorOptions: { bytes, strength, bass, treble, hold, voice } })   bytes: the module
//   in   { strength, bass, treble, hold }    the knobs, hold being true or false
//        { voice }                           what is heard: one of VOICES
//        { room }                            how far the whole song needs to be turned down, in dB
//   out  { held, room, loud }                in dB, when they have changed: how far the bass is
//                                            held back, how far all sounds are turned down, and
//                                            how loud the bass of the song itself is
//        { failed }                          a fault of this program; the song goes on as it is
//        { slow: true }                      this machine has no time for it; so does the song
//
// This thread has no fetch and no TextDecoder, so the page fetches the module, and module.js is not
// used here.
//
// A thread that is late is heard as a crackle, and a turned knob is ten times the work for a
// moment (live.hpp). So the player finds out how long a block takes here, and does no more at once
// than fits in a third of the time: on a slow machine a knob is heard later.
const BLOCK = 128;
const VOICES = ["original", "contour", "boost"]; // as `wav_app::voice` counts them (live.hpp)
const SHARE = 1 / 3; // of the time, for the work of a turned knob
const TOO_DEAR = 0.3; // of the time, for one block: with the least work of a turn it is 0.9

registerProcessor("contour", class extends AudioWorkletProcessor {
  #exports = null;
  #channels;
  #said = { held: 0, room: 0, loud: -100 };
  #blocks = 0;
  #spent = { ms: 10, blocks: 100 }; // how long blocks took lately; at first, a guess of a slow machine
  #most = 2; // blocks of the memory at once, for `play`

  constructor({ channelCount, processorOptions: { bytes, ...now } }) {
    super();
    this.#channels = channelCount;
    this.#try(() => {
      const panic = (at, length) => {
        const words = new Uint8Array(this.#exports.memory.buffer, at, length);
        throw new Error(String.fromCharCode(...words));
      };
      this.#exports = new WebAssembly.Instance(new WebAssembly.Module(bytes), { vtr: { panic } }).exports;
      this.#exports._initialize();
      if (!this.#exports.start(sampleRate, channelCount, now.strength, now.bass, now.treble, now.hold))
        throw new Error(`no player for ${sampleRate} Hz, ${channelCount} channels`);
      this.#exports.hear(VOICES.indexOf(now.voice));
    });
    this.port.onmessage = ({ data }) => this.#try(() => this.#hear(data));
  }

  #try(what) {
    if (this.#exports === undefined) return;
    try {
      what();
    } catch (error) {
      this.#exports = undefined; // what the module holds may be half changed
      this.port.postMessage({ failed: String(error) });
    }
  }
  #hear({ strength, bass, treble, hold, voice, room }) {
    if (strength !== undefined) this.#exports.set(strength, bass, treble, hold);
    if (voice !== undefined) this.#exports.hear(VOICES.indexOf(voice));
    if (room !== undefined) this.#exports.make_room(room);
  }

  process([input], [output]) {
    this.#try(() => {
      const { memory, sound_at, play } = this.#exports;
      const at = (channel) => new Float32Array(memory.buffer, sound_at(channel), BLOCK);
      for (let channel = 0; channel < this.#channels; ++channel)
        if (input[channel]) at(channel).set(input[channel]);
        else at(channel).fill(0);
      const begun = Date.now();
      const did = play(this.#most);
      this.#learn(Date.now() - begun, did);
      for (let channel = 0; channel < this.#channels; ++channel) output[channel].set(at(channel));
      if (this.#exports && ++this.#blocks % Math.ceil(sampleRate / BLOCK / 30) === 0) this.#say(); // 30 a second
    });
    if (this.#exports === undefined) input.forEach((channel, i) => output[i]?.set(channel));
    return true;
  }
  // This thread's only clock has whole milliseconds, and most blocks take less. But as many begin
  // just before a new one as take a part of it, so the sum over many blocks is right.
  #learn(ms, blocks) {
    const spent = this.#spent, has = 1000 * BLOCK / sampleRate;
    spent.ms += Math.min(Math.max(ms, 0), 10); // the clock may be set, and the computer may sleep
    spent.blocks += blocks;
    const each = spent.ms / spent.blocks;
    this.#most = Math.min(Math.max(Math.floor(SHARE * has / each) - 1, 2), 1000);
    if (spent.blocks < 1000) return; // 0.7 s at 192 kHz, 2.7 s at 48 kHz
    spent.ms /= 2; // what was lately counts more
    spent.blocks /= 2;
    if (each < TOO_DEAR * has) return;
    this.#exports = undefined;
    this.port.postMessage({ slow: true });
  }
  #say() {
    const now = { held: this.#exports.held_db(), room: this.#exports.room_db(), loud: Math.max(this.#exports.bass_db(), -100) };
    if (Math.abs(now.held - this.#said.held) < 0.02 && now.room === this.#said.room && Math.abs(now.loud - this.#said.loud) < 0.1) return;
    this.#said = now;
    this.port.postMessage(now);
  }
});
