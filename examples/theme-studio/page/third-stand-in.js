// TEMPORARY, for the look at the page alone: answers what the module will say about a third color
// until the library has one. Its colors are the browser's, not the library's, and neither the
// snippet nor the address knows them. Goes with the merge of the library's third color.
export function standIn(module) {
  const pen = new OffscreenCanvas(1, 1).getContext("2d", { willReadFrequently: true });
  const channels = (color) => {
    pen.fillStyle = color;
    pen.fillRect(0, 0, 1, 1);
    return [...pen.getImageData(0, 0, 1, 1).data].slice(0, 3);
  };
  const hex = (color) => "#" + channels(color).map((each) => each.toString(16).padStart(2, "0")).join("");
  const away = (a, b) => channels(a).reduce((sum, each, i) => sum + Math.abs(each - channels(b)[i]), 0);
  const { call, ask, tell } = module;
  let state = 0, own = "", byTriad = false;
  const other = (which) => {
    const by = [[30, -30], [120, 240], [150, 210]][which];
    if (!by) return "";
    const first = ask.call(module, "partner", "", which), seed = ask.call(module, "seed");
    const both = by.map((degrees) => hex(`oklch(from ${seed} l c calc(h + ${degrees}))`));
    return away(both[0], first) > away(both[1], first) ? both[0] : both[1];
  };
  const harmony = () => call.call(module, "harmony");
  const color = () => (state === 2 ? own : state === 1 ? other(harmony()) : "");
  const calls = {
    partner_count: (which) => [2, 2, 2, 1][which],
    third: () => state,
    can_find_third: () => Number(harmony() !== 3 && harmony() !== 4),
    find_third: () => (state = 1),
    set_third: () => { own = hex(ask.call(module, "held")); state = 2; },
    drop_third: () => { state = 0; },
    set_harmony: (which) => {
      call.call(module, "set_harmony", which);
      if (which === 1 && state === 0) { state = 1; byTriad = true; }
      else if (state === 1 && which !== 1 && (byTriad || which === 3)) { state = 0; byTriad = false; }
    },
  };
  module.call = (name, ...rest) => (calls[name] ? calls[name](...rest) ?? 0 : call.call(module, name, ...rest));
  module.ask = (name, ...rest) => {
    if (name === "other_partner") return rest[1] === 4 ? color() : other(rest[1]);
    const says = ask.call(module, name, ...rest);
    if (name === "role_names") return says + "\nthird\tThird color\tThird\nthird-text\tThird color as text\tText\nthird-tint\tUnder the third color\tTint";
    if (name === "style" && state) {
      const now = color();
      return `${says};--third:${now};--on-third:${channels(now)[1] > 120 ? "#111" : "#fff"};--third-tint:color-mix(in oklab, ${now} 18%, var(--surface));--third-text:color-mix(in oklab, ${now} 60%, var(--text))`;
    }
    if (name === "color_of" && rest[0].includes("third")) return color();
    return says;
  };
  module.tell = (name, ...rest) => {
    if (name === "undo_part" && rest[0] === "third") return (state = 0), 1;
    return tell.call(module, name, ...rest);
  };
}
