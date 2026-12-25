// WAV files for the tests, made of whole numbers, so that same_as_page_test.py makes the same
// bytes. A deep square wave under noise: with more bass it passes full scale.
export const formats = { u8: [1, 1], s16: [1, 2], s24: [1, 3], s32: [1, 4], f32: [3, 4], f64: [3, 8] };

const text = (at, words) => [...words].forEach((c, i) => { at[i] = c.charCodeAt(0); });

// The file's bytes. `tidy` is false for a file with other chunks before and after the sound.
export function wav({ format, rate, channels, frames, tidy = true }) {
  const [tag, width] = formats[format];
  const extended = channels > 2, head = extended ? 40 : 16, extra = tidy ? 0 : 14;
  const data = frames * channels * width, at = 12 + extra + 8 + head + 8;
  const bytes = new Uint8Array(at + data + data % 2 + extra), view = new DataView(bytes.buffer);
  text(bytes, "RIFF");
  view.setUint32(4, bytes.length - 8, true);
  text(bytes.subarray(8), "WAVE");
  if (!tidy) for (const place of [12, bytes.length - 14]) {
    text(bytes.subarray(place), "LIST");
    view.setUint32(place + 4, 5, true);
    text(bytes.subarray(place + 8), "words\0");
  }
  const fmt = 12 + extra;
  text(bytes.subarray(fmt), "fmt ");
  view.setUint32(fmt + 4, head, true);
  view.setUint16(fmt + 8, extended ? 0xfffe : tag, true);
  view.setUint16(fmt + 10, channels, true);
  view.setUint32(fmt + 12, rate, true);
  view.setUint32(fmt + 16, rate * channels * width, true);
  view.setUint16(fmt + 20, channels * width, true);
  view.setUint16(fmt + 22, width * 8, true);
  if (extended) {
    view.setUint16(fmt + 24, 22, true);
    view.setUint16(fmt + 26, width * 8, true);
    view.setUint16(fmt + 32, tag, true);
    bytes.set([0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71], fmt + 34);
  }
  text(bytes.subarray(at - 8), "data");
  view.setUint32(at - 4, data, true);
  let seed = 1, place = at;
  const half = Math.floor(rate / 120);
  for (let frame = 0; frame < frames; ++frame) {
    const wave = Math.floor(frame / half) % 2 ? 20000 : -20000;
    for (let channel = 0; channel < channels; ++channel, place += width) {
      seed = (Math.imul(seed, 1664525) + 1013904223) >>> 0;
      const sample = wave + (seed >>> 19) - 4096, low = seed & 255; // 13 bits of noise
      if (format === "u8") bytes[place] = (sample >> 8) + 128;
      else if (format === "s16") view.setInt16(place, sample, true);
      else if (format === "s24") {
        bytes[place] = low;
        view.setInt16(place + 1, sample, true);
      } else if (format === "s32") view.setInt32(place, sample * 65536 + low, true);
      else if (format === "f32") view.setFloat32(place, sample / 16384, true); // above full scale
      else view.setFloat64(place, sample / 65536, true);
    }
  }
  return bytes;
}
