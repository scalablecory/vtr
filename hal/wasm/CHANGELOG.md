# Changelog: wasm

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- First version: `VTR_WASM_EXPORT`, `text_buffer`, the runtime of a module without
  exceptions, and `page/module.js`. Hazard: "Bytes are the page's".
- `tell` in `page/module.js`: a text in, a number out.
- `VTR_WASM_IMPORT`: a function of the page's that the module calls, given to `Module.load`;
  and `view`, the module's memory, where such a function puts bytes.
