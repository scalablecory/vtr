// Contour on one file, in a thread beside the page, so that the page never waits for it. The page
// starts this worker for each task, posts one message, and ends the worker to stop it:
//
//   in   { file }                                 a File or Blob, to look at
//        { file, round }                          and to find `rooms` for, in one round of ROUNDS
//                                                 (level.js)
//        { file, save: { bass, treble, movement, voice }, room }   to be saved: the knobs, two
//                                                 from 0 to 1 and the last from -1; "contour"
//                                                 or "boost", the ordinary one; and `levelAt`
//                                                 that treble, if it is known
//   out  { form: { rate, channels, seconds, bits } }   it is a file that can be read
//        { done: 0 to 1 }                         now and then
//        { rooms }                                for `together`, first for no treble alone, and
//                                                 again with each other place
//        { result, turned }                       a Blob, and in dB how far it is turned down
//        { refused }                              a sentence for the visitor
//        { failed }                               a fault of this program, in words for its authors
//
// The module asks for the file's bytes in the middle of its work, which only a worker can answer,
// with FileReaderSync. Of the file and of the result, a piece each is in memory here; the pieces
// of the result become Blobs, which the browser keeps where it likes, on the disk if they are many.
import { ROUNDS, TREBLES, levelAt } from "./level.js";
import { Module } from "./module.js";

const VOICES = { contour: 1, boost: 2 }; // as `wav_app::voice` counts them (live.hpp)
const PIECE = 4 << 20;
const reader = new FileReaderSync();

onmessage = async ({ data: { file, round: only, save, room } }) => {
  let piece = new Uint8Array(0), from = 0; // of the file
  let out = new Uint8Array(PIECE), used = 0; // of the result
  const parts = [];
  let rounds = 1, round = 0, reached = 0; // how often the file is gone through, and how far it is now
  let last = 0;

  const say = (at) => {
    if (at < reached) round += 1; // from the beginning again
    reached = at;
    const now = performance.now();
    if (now - last < 100) return;
    last = now;
    postMessage({ done: Math.min((round + at / file.size) / rounds, 1) });
  };
  const read = (at, to, count) => {
    const into = module.view(to, count);
    for (let done = 0; done < count;) {
      const next = at + done - from;
      if (next < 0 || next >= piece.length) {
        from = at + done;
        try {
          piece = new Uint8Array(reader.readAsArrayBuffer(file.slice(from, from + PIECE)));
        } catch { // it was moved or changed since it was chosen
          return 0;
        }
        if (piece.length === 0) return 0;
        say(from);
        continue;
      }
      const some = piece.subarray(next, next + count - done);
      into.set(some, done);
      done += some.length;
    }
    return 1;
  };
  const write = (at, count) => {
    const some = module.view(at, count);
    for (let done = 0; done < count;) {
      const now = some.subarray(done, done + PIECE - used);
      out.set(now, used);
      used += now.length;
      done += now.length;
      if (used === PIECE && !keep()) return 0;
    }
    return 1;
  };
  // Makes a Blob of what is in `out`. A browser without room for it says nothing until the Blob is
  // read, so a byte of it is read.
  const keep = () => {
    const part = new Blob([out.subarray(0, used)]);
    try {
      reader.readAsArrayBuffer(part.slice(0, 1));
    } catch {
      return false;
    }
    parts.push(part);
    used = 0;
    return true;
  };

  let module;
  try {
    module = await Module.load("./contour_page.wasm", { read, write });
    const step = (name, ...numbers) => {
      if (module.call(name, ...numbers)) return true;
      postMessage({ refused: module.ask("said") });
      return false;
    };
    if (!step("open", file.size)) return;
    postMessage({ form: {
      rate: module.call("rate"), channels: module.call("channels"), seconds: module.call("seconds"),
      bits: module.call("bits"),
    } });
    if (only === undefined && !save) return;
    if (module.call("rounds") !== ROUNDS) throw new Error("level.js has other rounds than visitor.hpp");
    round = reached = 0; // what was read to look at it does not count
    rounds = (room === undefined ? (save ? ROUNDS : 1) * TREBLES.length : 0) + (save ? 2 : 0);
    if (room === undefined) {
      const rooms = [];
      for (const treble of TREBLES) {
        if (!(save ? step("measure_loudest", treble) : step("measure_round", only, treble))) return;
        rooms.push(Math.min(module.call("turned_db"), rooms.at(-1) ?? 0));
        if (!save) postMessage({ rooms });
      }
      if (!save) return;
      room = levelAt(rooms, save.treble);
    }
    module.call("set_turned", room);
    // Chromium keeps 500 MB of Blobs at most until it has looked at how much memory and disk there
    // is, which it may put off for long. It does so for a Blob made of a stream, and waits.
    await new Response(new Blob(["-"]).stream()).blob();
    if (!step("save", save.bass, save.treble, save.movement, VOICES[save.voice])) return;
    if (!keep()) {
      postMessage({ refused: module.ask("no_room") });
      return;
    }
    postMessage({ result: new Blob(parts, { type: "audio/wav" }), turned: module.call("turned_db") });
  } catch (error) {
    postMessage({ failed: String(error) });
  }
};
