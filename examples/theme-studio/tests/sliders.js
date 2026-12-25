// What moves when one slider alone moves, over its whole range: for page_test.html, on a screen
// with sRGB, and screen_test.html, on one with Display P3 too.

// `find` finds an element of the page and `drawn` waits until it is drawn. Gives a line for each
// slider, and one for what is black, white or gray.
export async function sliders(page, find, drawn) {
  const move = async (id, value) => {
    find(id).value = value;
    find(id).dispatchEvent(new page.Event("input", { bubbles: true }));
    await drawn();
  };
  const place = () => ({ x: parseFloat(find("#knob").style.left), y: parseFloat(find("#knob").style.top) });
  const start = async () => {
    await move("#hue", 40);
    await move("#lightness", 60);
    await move("#strength", 70);
  };
  // The farthest that `off` gives, in parts of a hundred, while a slider goes from end to end.
  const farthest = async (id, off) => {
    let most = 0;
    for (let value = 0; value <= 100; value += 4) {
      await move(id, value);
      most = Math.max(most, off(value, place()));
    }
    return most < 0.02 ? "stays" : `off by ${most.toFixed(2)}`;
  };
  const lines = [];

  await start();
  let from = place();
  lines.push(`hue: along the field as along the slider: ${await farthest("#hue", (value, at) => Math.abs(at.x - value))}`);
  await start();
  lines.push(`hue: the height ${await farthest("#hue", (value, at) => Math.abs(at.y - from.y))}`);
  await start();
  lines.push(`lightness: the place from left to right ${await farthest("#lightness", (value, at) =>
    Math.max(Math.abs(at.x - from.x), Math.abs(Number(find("#hue").value) - 40)))}`);
  await start();
  lines.push(`strength: the place ${await farthest("#strength", (value, at) => Math.hypot(at.x - from.x, at.y - from.y))}`);

  // The handle of the strength, in the field's part of its slider and in the last one.
  const handle = [];
  for (const strength of [70, 100])
    for (const id of ["#hue", "#lightness"]) {
      await start();
      await move("#strength", strength);
      handle.push(await farthest(id, () => Math.abs(Number(find("#strength").value) - strength)));
    }
  lines.push(`the strength's handle while the hue or the lightness moves: ${handle.join(", ")}`);

  // Black, white and the grays have no hue of their own: the page keeps the one it had.
  const kept = [];
  for (const [id, value] of [["#lightness", 0], ["#lightness", 100], ["#strength", 0]]) {
    await start();
    await move(id, value);
    find(id).dispatchEvent(new page.Event("change", { bubbles: true }));
    await drawn();
    const [red, green, blue] = find("#hex").value.match(/[0-9a-f]{2}/g);
    kept.push(red === green && green === blue && Math.abs(place().x - from.x) < 0.02);
  }
  for (const typed of ["#000000", "#ffffff", "#808080"]) {
    await start();
    await move("#hex", typed);
    kept.push(find("#hex").value === typed && Math.abs(place().x - from.x) < 0.02);
  }
  lines.push(`black, white, gray, by the sliders and typed: the hue stays: ${kept.join(", ")}`);
  return lines;
}
