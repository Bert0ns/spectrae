// Plays the loop behind the first screen and offers a pause button. Without JavaScript, or when the
// system asks for reduced motion, the poster stays and the video is not downloaded.
(() => {
  const video = document.querySelector(".hero-visual");
  const button = document.getElementById("motion");
  const reduced = window.matchMedia("(prefers-reduced-motion: reduce)");

  const label = () => {
    button.textContent = video.paused ? "Play motion" : "Pause motion";
  };
  // A browser may refuse to play (data saver, low power); the poster stays.
  const play = () => video.play().catch(label);

  video.muted = true;
  video.addEventListener("play", label);
  video.addEventListener("pause", label);
  // No playable source: nothing to pause.
  // The browser reports an error on the last source only when it could play none of them.
  video.querySelector("source:last-of-type").addEventListener("error", () => (button.hidden = true));
  button.addEventListener("click", () => (video.paused ? play() : video.pause()));
  reduced.addEventListener("change", () => (reduced.matches ? video.pause() : play()));
  button.hidden = false;
  if (!reduced.matches) play();
})();
