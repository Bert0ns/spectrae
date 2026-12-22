// The contact form. It stays hidden, and the page offers only GitHub Issues, until data-endpoint
// holds the address of the Worker in contact/.
(() => {
  const form = document.getElementById("contact-form");
  const endpoint = form.dataset.endpoint;
  if (!endpoint || !window.crypto?.subtle) return;

  const WORK_BITS = 15; // As in contact/src/form.js.
  const button = form.querySelector("button");
  const status = document.getElementById("contact-status");
  const inputs = ["name", "email", "message", "website"].map((name) => form.elements[name]);
  const messages = {
    name: "Check your name: 80 characters at most.",
    email: "Check your email address.",
    message: "Check your message: 10 to 5,000 characters of plain text.",
    rate_limited: "Too many messages just now. Wait a minute, then try again.",
    spam: "The spam check refused your message. Check your device’s clock, reload this page, and try again.",
    failed: "Your message was not sent. Try again later, or open a GitHub issue instead.",
  };
  let sending = false;

  const sha256 = (text) => crypto.subtle.digest("SHA-256", new TextEncoder().encode(text));
  const hex = (buffer) => Array.from(new Uint8Array(buffer), (b) => b.toString(16).padStart(2, "0")).join("");

  // The spam check: a moment of this device's work, which tells nothing about its owner.
  const solve = async ({ time, name, email, message }) => {
    const digest = hex(await sha256(JSON.stringify([time, name, email, message])));
    for (let start = 0; ; start += 256) {
      const hashes = await Promise.all(Array.from({ length: 256 }, (_, i) => sha256(`${digest}.${start + i}`)));
      const found = hashes.findIndex((hash) => new DataView(hash).getUint32(0) >>> (32 - WORK_BITS) === 0);
      if (found >= 0) return start + found;
    }
  };

  const show = (state, text) => {
    status.dataset.state = state;
    status.textContent = text;
  };

  const setSending = (value) => {
    sending = value;
    // Not "disabled", which would drop the keyboard focus.
    button.setAttribute("aria-disabled", String(value));
    button.textContent = value ? "Sending…" : "Send message";
    for (const input of inputs) input.readOnly = value;
  };

  form.addEventListener("submit", async (event) => {
    event.preventDefault();
    if (sending) return;
    setSending(true);
    show("pending", "Sending…");
    for (const input of inputs) input.removeAttribute("aria-invalid");

    let result = { error: "failed" };
    try {
      const fields = Object.fromEntries(inputs.map((input) => [input.name, input.value]));
      fields.time = Date.now();
      fields.nonce = await solve(fields);
      const response = await fetch(endpoint, {
        method: "POST",
        headers: { "Content-Type": "application/json" },
        body: JSON.stringify(fields),
        signal: AbortSignal.timeout(20000),
      });
      result = await response.json();
    } catch {
      // Offline, blocked, or not an answer from the Worker: "failed".
    }
    setSending(false);

    if (result.ok) {
      show("sent", `Sent. An answer will come to ${form.elements.email.value.trim()}.`);
      form.reset();
      return;
    }
    show("error", messages[result.field] ?? messages[result.error] ?? messages.failed);
    const wrong = result.field && form.elements[result.field];
    if (wrong) {
      wrong.setAttribute("aria-invalid", "true");
      wrong.focus();
    }
  });

  document.getElementById("write").hidden = false;
})();
