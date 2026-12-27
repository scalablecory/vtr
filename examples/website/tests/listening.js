// What a page plays, as it goes to the loudspeakers, and a file for it to play.
import { until } from "/_test/page.js";
import { wav } from "/_sounds/sounds.js";

// From here on the sound of `page` is listened to. `context()` is what plays it.
export function listening(page) {
  let listener = null;
  const { connect } = page.AudioNode.prototype;
  page.AudioNode.prototype.connect = function (to) {
    if (to === this.context.destination) {
      listener = new page.AnalyserNode(this.context, { fftSize: 32768, smoothingTimeConstant: 0 });
      connect.call(this, listener);
    }
    return connect.call(this, to);
  };
  return {
    // How high the last 0.7 seconds are at `hz`, in dB.
    height(hz) {
      const all = new Float32Array(listener.fftSize);
      listener.getFloatTimeDomainData(all);
      let a = 0, b = 0;
      all.forEach((sample, i) => {
        const turn = 2 * Math.PI * hz * i / listener.context.sampleRate, window = 1 - Math.cos(2 * Math.PI * i / all.length);
        a += window * sample * Math.sin(turn);
        b += window * sample * Math.cos(turn);
      });
      return 20 * Math.log10(2 * Math.hypot(a, b) / all.length);
    },
    // While something plays: so long by the sound's own clock, which stands when the computer is busy.
    hears(ms) {
      const { context } = listener, end = context.currentTime + ms / 1000;
      return until(() => context.currentTime >= end, "the sound to go on");
    },
  };
}
// 1000 and 10000 Hz and the lower tones `lows`, 16 bits stereo, those `bass` high.
export function tones(seconds, bass, lows = [60], rate = 44100, high = 0.02) {
  const bytes = wav({ format: "s16", rate, channels: 2, frames: rate * seconds }), view = new DataView(bytes.buffer);
  for (let i = 0; i < rate * seconds; ++i) {
    const at = (hz) => Math.sin(2 * Math.PI * hz * i / rate);
    const low = lows.reduce((sum, hz) => sum + at(hz), 0);
    for (const channel of [0, 2]) view.setInt16(44 + 4 * i + channel, 32767 * (bass * low + 0.05 * at(1000) + high * at(10000)), true);
  }
  return bytes;
}
