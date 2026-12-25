// What a test page imports, as "/_test/tree.js", to see a page as a screen reader does and to use
// it with real keys. Both come from the browser that the test runs in, over its debugging port,
// which run_page.py opens for a page that names this file.

const keys = {
  Tab: [9], Enter: [13, "\r"], Escape: [27], Space: [32, " "], Home: [36], End: [35],
  ArrowLeft: [37], ArrowUp: [38], ArrowRight: [39], ArrowDown: [40],
};
const held = { alt: 1, control: 2, shift: 8 };
// Nodes that say nothing by themselves: the pieces of a text, and boxes.
const silent = new Set(["StaticText", "InlineTextBox", "generic", "none", "LineBreak"]);

async function address(most) {
  for (const end = performance.now() + most; performance.now() < end;) {
    const answer = await fetch("/_test/tools");
    if (answer.status === 200) return answer.text();
    await new Promise((done) => setTimeout(done, 50));
  }
  throw new Error("the browser gave no debugging port");
}

// Connects to the browser. The answer has three calls:
//   await tree(window)  the nodes of the page in that window, in the order that they are read:
//                       { role, name, description, value, states }, the states by name;
//   await press("Tab", { shift: true })  a key where the focus is, as a person presses it;
//   await type("#6d28d9")  a text there.
// What it cannot say is how a certain screen reader reads this aloud.
export async function connect(most = 10000) {
  const socket = new WebSocket(await address(most)), waiting = new Map();
  await new Promise((done, failed) => {
    socket.onopen = done;
    socket.onerror = () => failed(new Error("the debugging port does not answer"));
  });
  let last = 0, session;
  socket.onmessage = ({ data }) => {
    const { id, result, error } = JSON.parse(data);
    if (id === undefined) return; // an event
    const [done, failed] = waiting.get(id);
    waiting.delete(id);
    if (error) failed(new Error(`the browser refuses: ${error.message}`));
    else done(result);
  };
  const ask = (method, params = {}) => new Promise((done, failed) => {
    waiting.set(++last, [done, failed]);
    socket.send(JSON.stringify({ id: last, method, params, sessionId: session }));
  });
  const { targetInfos } = await ask("Target.getTargets");
  const { targetId } = targetInfos.find(({ type, url }) => type === "page" && url.endsWith("/_test/frame"));
  session = (await ask("Target.attachToTarget", { targetId, flatten: true })).sessionId;

  const frameOf = (at, url) => at.frame.url + (at.frame.urlFragment ?? "") === url ? at.frame.id
    : at.childFrames?.map((each) => frameOf(each, url)).find(Boolean);
  return {
    async tree(page) {
      const frameId = frameOf((await ask("Page.getFrameTree")).frameTree, page.location.href);
      if (!frameId) throw new Error(`no frame has ${page.location.href}`);
      const { nodes } = await ask("Accessibility.getFullAXTree", { frameId });
      const byId = new Map(nodes.map((each) => [each.nodeId, each])), out = [];
      const read = async (node) => {
        if (!node.ignored && !silent.has(node.role.value)) {
          const states = Object.fromEntries((node.properties ?? []).map(({ name, value }) => [name, value.value]));
          // The words for a slider's value reach a screen reader, but are not in this answer.
          let words;
          if (node.role.value === "slider") {
            const { node: { attributes } } = await ask("DOM.describeNode", { backendNodeId: node.backendDOMNodeId });
            const at = attributes.indexOf("aria-valuetext");
            if (at % 2 === 0) words = attributes[at + 1];
          }
          out.push({
            role: node.role.value, name: node.name?.value ?? "", description: node.description?.value ?? "",
            value: words ?? node.value?.value, states,
          });
        }
        for (const id of node.childIds) if (byId.has(id)) await read(byId.get(id));
      };
      await read(nodes[0]);
      return out;
    },
    type: (text) => ask("Input.insertText", { text }),
    async press(key, more = {}) {
      const [code, text] = keys[key];
      const modifiers = Object.keys(more).reduce((sum, name) => sum | (more[name] ? held[name] : 0), 0);
      const event = { key: key === "Space" ? " " : key, code: key, windowsVirtualKeyCode: code, modifiers };
      await ask("Input.dispatchKeyEvent", { type: text ? "keyDown" : "rawKeyDown", text, ...event });
      await ask("Input.dispatchKeyEvent", { type: "keyUp", ...event });
    },
  };
}
