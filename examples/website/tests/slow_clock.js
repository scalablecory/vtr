// For contour_test.html: a clock in the audio thread that goes on by so many milliseconds each time
// somebody looks, as "slow_clock.js?0.5" says, so that every block of sound seems to take as long.
const took = Number(import.meta.url.split("?")[1]);
let now = 0;
Date.now = () => now += took;
