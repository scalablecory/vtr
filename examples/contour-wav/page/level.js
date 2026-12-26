// How far a song is turned down to leave room for its boosts, by the place of the treble knob.
// worker.js finds it at each of TREBLES, for all settings of the bass; `levelAt` has it between
// them. The highest sample grows faster the higher the treble already is, so a straight line
// between two places turns down enough. Where it does not, the player and the worker see it
// (live.hpp, visitor.hpp).
export const TREBLES = [0, 0.25, 0.5, 0.75, 1];

// How many workers share that work, each with one round through the file for a place: the
// `rounds` of visitor.hpp. So the first level is there as soon as the longest round is over.
export const ROUNDS = 3;

// The rooms of a song from those that each round has `found` so far: of the places that all have.
export const together = (found) =>
  found[0].map((_, i) => Math.min(...found.map((rooms) => rooms[i]))).slice(0, Math.min(...found.map(({ length }) => length)));

// Whether `rooms`, those of the first places, are enough for that treble.
export const reaches = (rooms, treble) => rooms.length > Math.ceil(treble * (TREBLES.length - 1));

// In dB, 0 or less, down to a whole tenth. Beyond the last of `rooms`, that one; one is there.
export function levelAt(rooms, treble) {
  const at = treble * (TREBLES.length - 1), low = Math.min(Math.floor(at), TREBLES.length - 2);
  const [from, to] = [low, low + 1].map((i) => rooms[i] ?? rooms.at(-1));
  return Math.floor(10 * (from + (to - from) * (at - low)) + 1e-6) / 10 + 0; // + 0: no -0
}
