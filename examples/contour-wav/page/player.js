// Contour in the browser's audio thread: an AudioWorklet that runs the module contour_live.wasm
// (live_module.cpp) on what the page plays.
//
//   new AudioWorkletNode(context, "contour", { channelCount, channelCountMode: "explicit",
//     processorOptions: { bytes, strength, bass, treble, hold, on } })      bytes: the module
//   in   { strength, bass, treble, hold }    the knobs, hold being true or false
//        { on }                              with Contour, or the song as it is
//        { room }                            how far the whole song needs to be turned down, in dB
//   out  { held, room }                      in dB, when they have changed: how far the bass is
//                                            held back, and how far both sounds are turned down
//        { failed }                          a fault of this program; the song goes on as it is
//
// This thread has no fetch and no TextDecoder, so the page fetches the module, and module.js is not
// used here.
const BLOCK = 128;

registerProcessor("contour", class extends AudioWorkletProcessor {
  #exports = null;
  #channels;
  #said = { held: 0, room: 0 };
  #blocks = 0;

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
      this.#exports.with_contour(now.on);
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
  #hear({ strength, bass, treble, hold, on, room }) {
    if (strength !== undefined) this.#exports.set(strength, bass, treble, hold);
    if (on !== undefined) this.#exports.with_contour(on);
    if (room !== undefined) this.#exports.make_room(room);
  }

  process([input], [output]) {
    this.#try(() => {
      const { memory, sound_at, play } = this.#exports;
      const at = (channel) => new Float32Array(memory.buffer, sound_at(channel), BLOCK);
      for (let channel = 0; channel < this.#channels; ++channel)
        if (input[channel]) at(channel).set(input[channel]);
        else at(channel).fill(0);
      play();
      for (let channel = 0; channel < this.#channels; ++channel) output[channel].set(at(channel));
      if (++this.#blocks % Math.ceil(sampleRate / BLOCK / 30) === 0) this.#say(); // 30 a second
    });
    if (this.#exports === undefined) input.forEach((channel, i) => output[i]?.set(channel));
    return true;
  }
  #say() {
    const now = { held: this.#exports.held_db(), room: this.#exports.room_db() };
    if (Math.abs(now.held - this.#said.held) < 0.02 && now.room === this.#said.room) return;
    this.#said = now;
    this.port.postMessage(now);
  }
});
