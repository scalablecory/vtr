// The demo song of the page of Contour, as a WAV file in memory: from there on it takes the way of a
// file that the visitor chose. The browser decodes it, whatever kind of file it is, at the song's own
// rate, so that nothing is converted.
//
//   const file = await fetchSong("song/a.mp3", 44100, "A title");

const FADE_IN = 0.03, FADE_OUT = 2; // seconds: it is cut out of the middle of a song

export async function fetchSong(address, rate, title) {
  const answer = await fetch(address); // a server's error page is no sound: `decodeAudioData` throws
  const sound = await new OfflineAudioContext(2, 1, rate).decodeAudioData(await answer.arrayBuffer());
  return new File([wav(sound)], `${title}.wav`, { type: "audio/wav" });
}

// 16 bits. A decoder can give samples beyond full scale: then all of it is a little softer.
export function wav(sound) {
  const { length, numberOfChannels, sampleRate } = sound;
  const channels = Array.from({ length: numberOfChannels }, (_, i) => sound.getChannelData(i));
  let most = 1;
  for (const each of channels) for (const sample of each) most = Math.max(most, Math.abs(sample));
  const bytes = new Uint8Array(44 + 2 * length * numberOfChannels), view = new DataView(bytes.buffer);
  const word = (at, letters) => bytes.set([...letters].map((each) => each.charCodeAt(0)), at);
  word(0, "RIFF");
  view.setUint32(4, bytes.length - 8, true);
  word(8, "WAVEfmt ");
  view.setUint32(16, 16, true);
  view.setUint16(20, 1, true);
  view.setUint16(22, numberOfChannels, true);
  view.setUint32(24, sampleRate, true);
  view.setUint32(28, 2 * sampleRate * numberOfChannels, true);
  view.setUint16(32, 2 * numberOfChannels, true);
  view.setUint16(34, 16, true);
  word(36, "data");
  view.setUint32(40, bytes.length - 44, true);
  let at = 44;
  for (let i = 0; i < length; ++i) {
    const loud = Math.min(1, i / (FADE_IN * sampleRate), (length - 1 - i) / (FADE_OUT * sampleRate)) * 32767 / most;
    for (const each of channels) {
      view.setInt16(at, Math.round(each[i] * loud), true);
      at += 2;
    }
  }
  return bytes;
}
