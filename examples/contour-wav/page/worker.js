// Contour on one file, in a thread beside the page, so that the page never waits for it. The page
// starts this worker for each result, posts one message, and ends the worker to stop it:
//
//   in   { file, strength, bass, treble }     a File or Blob, and the knobs (visitor.hpp)
//   out  { form: { rate, channels, seconds, bits, mostTreble } }   it is a file that can be read
//        { done: 0 to 1 }                     now and then
//        { result, turned, before, after }    a Blob, in dB how far it is turned down, and the
//                                             two loudnesses in LUFS, NaN for none
//        { refused }                          a sentence for the visitor
//        { failed }                           a fault of this program, in words for its authors
//
// The module asks for the file's bytes in the middle of its work, which only a worker can answer,
// with FileReaderSync. Of the file and of the result, a piece each is in memory here; the pieces
// of the result become Blobs, which the browser keeps where it likes, on the disk if they are many.
import { Module } from "./module.js";

const PIECE = 4 << 20;
const reader = new FileReaderSync();

onmessage = async ({ data: { file, strength, bass, treble } }) => {
  let piece = new Uint8Array(0), from = 0; // of the file
  let out = new Uint8Array(PIECE), used = 0; // of the result
  const parts = [];
  let round = 0, last = 0; // the file is gone through twice, for `done`

  const say = (at) => {
    const now = performance.now();
    if (now - last < 100) return;
    last = now;
    postMessage({ done: (round + at / file.size) / 2 });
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
    const knobs = [strength, bass, treble];
    const step = (name, ...numbers) => {
      if (module.call(name, ...numbers)) return true;
      postMessage({ refused: module.ask("said") });
      return false;
    };
    if (!step("open", file.size)) return;
    postMessage({ form: {
      rate: module.call("rate"), channels: module.call("channels"), seconds: module.call("seconds"),
      bits: module.call("bits"), mostTreble: module.call("most_treble_db"),
    } });
    if (!step("measure", ...knobs)) return;
    round = 1;
    // Chromium keeps 500 MB of Blobs at most until it has looked at how much memory and disk there
    // is, which it may put off for long. It does so for a Blob made of a stream, and waits.
    await new Response(new Blob(["-"]).stream()).blob();
    if (!step("apply", ...knobs)) return;
    if (!keep()) {
      postMessage({ refused: module.ask("no_room") });
      return;
    }
    postMessage({
      result: new Blob(parts, { type: "audio/wav" }), turned: module.call("turned_db"),
      before: module.call("loudness_before"), after: module.call("loudness_after"),
    });
  } catch (error) {
    postMessage({ failed: String(error) });
  }
};
