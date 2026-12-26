// A recorded screen that plays by itself and can be stopped, for the image #screen and the button
// #pause of a page.
//
//   const screen = recording({ moving: "screen.gif", held: () => false, shown: (moves) => {} });
//   screen.show();    after what `held` answers has changed
//   screen.calm       the person's system asks for less motion
//
// A GIF cannot be stopped, so a stopped one is a picture of its own. The page opens with that one
// too, and the recording goes on from it, as it does each time round. `held` says that the
// page needs the picture to stand still now; `shown` hears whether it moves.
const calm = matchMedia("(prefers-reduced-motion: reduce)");
const STILL = "screen.png";

export function recording({ moving, held = () => false, shown = () => {} }) {
  const screen = document.getElementById("screen"), pause = document.getElementById("pause");
  let paused = calm.matches;
  let started = false; // it has come, and the picture was seen for a while
  function show() {
    const moves = started && !paused && !held(), wanted = moves ? moving : STILL;
    if (screen.getAttribute("src") !== wanted) screen.src = wanted;
    pause.textContent = paused ? "Play" : "Pause";
    pause.hidden = false;
    pause.classList.toggle("away", held());
    shown(!paused && !held());
  }
  function play() {
    started = true;
    show();
  }
  pause.addEventListener("click", () => {
    paused = !paused;
    play();
  });
  show();
  if (!paused) {
    const comes = new Image();
    comes.onload = () => setTimeout(play, 2500);
    comes.src = moving;
  }
  return { show, get calm() { return calm.matches; } };
}
