// The demo songs of the page of Contour: a button for the picked one, which goes when there is a
// player, and one for the other song, or for the picked one while a file of the visitor's has the
// player. Nothing of a song is fetched before its button is pressed.
//
//   const demo = new Demo({ primes, pauses, takes });   what the page does then:
//     primes(rate)    a button was pressed, for a song at that rate: it may begin to play
//     pauses()        what plays now stops, but stays until the song has come
//     takes(file, rooms)   the song has come, with its rooms (contour/level.js). The page calls
//                     `chosen` and, when it plays, `there`
//   demo.chosen(file)      this file is the page's now, or null for none
//   demo.there(player)     it has its player, or it has none (false)
import { fetchSong } from "./contour_song.js";

const $ = (id) => document.getElementById(id);
const COMES = "Loading the song\u2026";

export class Demo {
  #page;
  #songs = [...document.querySelectorAll(".credit")]; // the two, by their credits
  #picked = this.#songs[0]; // the one that plays, or that the button plays
  #loading = ""; // the button that was pressed for a song that has no player yet: "demo", "other" or none
  #coming = null; // the song that `takes` is told of
  #file = null; // the page's, and whether it is a demo song, and has a player
  #own = false;
  #plays = false;
  #turn = 0; // how many files the page had: a song for an old one is dropped

  constructor(page) {
    this.#page = page;
    for (const by of ["demo", "other"]) $(by).addEventListener("click", () => this.#press(by));
    this.#offer();
  }
  chosen(file) {
    this.#turn += 1;
    if (file !== this.#coming) this.#loading = "";
    this.#own = file !== null && file !== this.#coming;
    this.#file = file;
    this.#coming = null;
    this.#plays = false;
    this.#offer();
  }
  there(player) {
    this.#plays = player;
    this.#loading = "";
    this.#offer();
  }

  // The song of the second button: the other one, or beside a file of the visitor's the picked one.
  get #other() { return this.#own && this.#plays ? this.#picked : this.#songs.find((each) => each !== this.#picked); }
  #offer() {
    const { activeElement } = document, there = !this.#plays;
    $("demo").hidden = !there;
    $("demo-says").textContent = this.#loading === "demo" ? COMES : "Play the demo song";
    $("choose").textContent = `${there ? "or use" : "Use"} ${this.#own ? "another" : "your own"} WAV file`;
    for (const each of this.#songs) each.hidden = this.#own || each !== this.#picked; // of the song that is offered or plays
    $("other").textContent = this.#loading === "other" ? COMES
      : this.#other === this.#picked ? "Play the demo song instead" : `Play ${this.#other.dataset.title} instead`;
    if (!there && activeElement === $("demo")) $("play").focus();
  }
  async #press(by) {
    if (this.#loading) return;
    const wanted = by === "other" ? this.#other : this.#picked, turn = this.#turn;
    const { song, rate, title } = wanted.dataset;
    this.#page.pauses();
    $("refused").hidden = true;
    this.#loading = by;
    this.#offer();
    this.#page.primes(Number(rate));
    try {
      const file = await fetchSong(song, Number(rate), title);
      if (turn !== this.#turn) return; // another was chosen meanwhile
      this.#picked = wanted;
      this.#coming = file;
      this.#page.takes(file, JSON.parse(wanted.dataset.rooms));
    } catch (error) {
      if (turn !== this.#turn) return;
      console.error(error);
      this.#loading = "";
      this.#offer();
      $("refused").textContent = "The demo song did not load. Press the button again, or use a WAV file of your own.";
      $("refused").hidden = false;
    }
  }
}
