// The page's side of vtr/wasm/module.hpp: loads a module, passes text, and turns a panic into
// an error with its message.
//
//   import { Module } from "./module.js";
//   const greeter = await Module.load("./greeting.wasm");
//   greeter.ask("greet", "Ada");

const encoder = new TextEncoder();
const strict = new TextDecoder("utf-8", { fatal: true }), lenient = new TextDecoder();

// The module panicked or trapped. What it holds may be half changed, so it takes no more calls:
// each throws the first error again. Load the module anew.
export class ModuleStopped extends Error {}

export class Module {
  #exports;
  #stopped = null; // the ModuleStopped, once there is one

  constructor(exports) {
    this.#exports = exports;
  }

  // Loads and starts the module at `url`. Rejects with what fetch or the browser says. `page` has
  // the functions that the module calls (VTR_WASM_IMPORT), by name: each gets the module's
  // numbers, and an error that it throws stops the module.
  static async load(url, page = {}) {
    const response = await fetch(url);
    if (!response.ok) throw new Error(`${url}: status ${response.status}`);
    let memory = null;
    const words = (at, length) => lenient.decode(new Uint8Array(memory.buffer, at, length));
    const panic = (message, length, file, fileLength, line) => {
      const where = fileLength ? ` (${words(file, fileLength)}:${line})` : "";
      throw new ModuleStopped(words(message, length) + where);
    };
    // Not instantiateStreaming, which needs a server that knows the type of a .wasm file.
    const { instance } = await WebAssembly.instantiate(await response.arrayBuffer(), {
      vtr: { panic }, page,
    });
    memory = instance.exports.memory;
    const module = new Module(instance.exports);
    module.call("_initialize");
    return module;
  }

  // Calls the export `name` with numbers and gives the number it returns.
  call(name, ...numbers) {
    if (this.#stopped) throw this.#stopped;
    const known = this.#exports[name];
    if (typeof known !== "function") throw new TypeError(`the module has no ${name}()`);
    try {
      return known(...numbers);
    } catch (error) {
      this.#stopped = error instanceof ModuleStopped
        ? error : new ModuleStopped(String(error), { cause: error });
      throw this.#stopped;
    }
  }

  // Calls the export `name` with the length of `text`, then `numbers`, and gives the number it
  // returns. Throws RangeError when `text` is longer than the module's buffer.
  tell(name, text, ...numbers) {
    const { read, written } = encoder.encodeInto(text, this.#text());
    if (read < text.length) throw new RangeError(`${name}: the text is too long for the module`);
    return this.call(name, written, ...numbers);
  }

  // The same for an export that answers with a text: the number is its length.
  ask(name, text = "", ...numbers) {
    const length = this.tell(name, text, ...numbers) >>> 0;
    return strict.decode(this.#text().subarray(0, length));
  }

  // A copy of `length` bytes of the module's memory at `at`, which an export returned.
  bytes(at, length) {
    return new Uint8ClampedArray(this.#exports.memory.buffer, at >>> 0, length).slice();
  }

  // The memory itself, for a function of the page's that the module gave the place: what is
  // written there the module has. Good until the next call or return.
  view(at, length) {
    return new Uint8Array(this.#exports.memory.buffer, at >>> 0, length);
  }

  // Made anew for each use: a view dies when the module's memory grows.
  #text() {
    return new Uint8Array(this.#exports.memory.buffer, this.call("text_at") >>> 0,
                          this.call("text_size"));
  }
}
