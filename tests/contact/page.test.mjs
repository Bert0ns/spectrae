// The page's script (site/contact.js) against the Worker, with a stand-in for the few DOM calls it makes.
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import { test } from "node:test";

import { ENDPOINT, ORIGIN, environment, fakeResend, post } from "./fakes.mjs";

const source = readFileSync(new URL("../../site/contact.js", import.meta.url), "utf8");

function element(extra) {
  const attributes = {};
  return {
    attributes,
    dataset: {},
    textContent: "",
    hidden: false,
    setAttribute: (name, value) => (attributes[name] = value),
    removeAttribute: (name) => delete attributes[name],
    ...extra,
  };
}

/** Runs the script on a page whose form holds `values`. */
function page(values, { endpoint = ENDPOINT, worker, env = environment() } = {}) {
  const inputs = ["name", "email", "message", "website"].map((name) => {
    const input = element({ name, value: values[name] ?? "", focus: () => (inputs.focused = name) });
    return input;
  });
  const button = element({ textContent: "Send message" });
  const status = element();
  const section = element({ hidden: true });
  let submit;
  const form = element({
    dataset: { endpoint },
    elements: Object.fromEntries(inputs.map((input) => [input.name, input])),
    querySelector: () => button,
    addEventListener: (_type, listener) => (submit = listener),
    reset: () => inputs.forEach((input) => (input.value = "")),
  });
  const byId = { "contact-form": form, "contact-status": status, write: section };
  const answer = worker ?? ((url, init) => post(env, init.body, { origin: ORIGIN }));
  const browserFetch = async (url, init) => {
    assert.equal(url, endpoint);
    return answer(url, init);
  };
  new Function("window", "document", "fetch", source)({ crypto }, { getElementById: (id) => byId[id] }, browserFetch);
  return { inputs, button, status, section, send: () => submit({ preventDefault() {} }) };
}

const VALUES = { name: "Ada", email: "ada@visitor.example", message: "Please remove that visual." };

test("shows no form without an endpoint", () => {
  const { section, send } = page(VALUES, { endpoint: "" });
  assert.equal(section.hidden, true);
  assert.throws(send, TypeError); // Nothing listens.
});

test("sends what the Worker accepts, and says so", async (t) => {
  const sent = fakeResend(t);
  const { inputs, button, status, section, send } = page(VALUES);
  assert.equal(section.hidden, false);

  const done = send();
  assert.equal(status.dataset.state, "pending");
  assert.equal(button.attributes["aria-disabled"], "true");
  assert.ok(inputs.every((input) => input.readOnly));
  await send(); // A second press while the first is on its way does nothing.
  await done;

  assert.equal(sent.length, 1);
  assert.equal(status.dataset.state, "sent");
  assert.match(status.textContent, /ada@visitor\.example/);
  assert.equal(button.attributes["aria-disabled"], "false");
  assert.equal(button.textContent, "Send message");
  assert.ok(inputs.every((input) => input.value === "" && !input.readOnly));
});

test("points at the field the Worker refused and keeps the text", async (t) => {
  fakeResend(t);
  const { inputs, status, send } = page({ ...VALUES, email: "ada@localhost" });
  await send();
  assert.equal(status.dataset.state, "error");
  assert.equal(status.textContent, "Check your email address.");
  assert.equal(inputs[1].attributes["aria-invalid"], "true");
  assert.equal(inputs.focused, "email");
  assert.equal(inputs[2].value, VALUES.message);
});

test("offers GitHub when the message cannot be sent", async () => {
  const offline = () => { throw new TypeError("offline"); };
  const errorPage = async () => new Response("<html>", { status: 500 });
  for (const worker of [offline, errorPage]) {
    const { inputs, status, send } = page(VALUES, { worker });
    await send();
    assert.equal(status.dataset.state, "error");
    assert.match(status.textContent, /GitHub/);
    assert.equal(inputs[2].value, VALUES.message);
  }
});

test("tells a sender to wait when rate limited", async (t) => {
  fakeResend(t);
  const env = environment({ CLIENT_LIMIT: { limit: async () => ({ success: false }) } });
  const { status, send } = page(VALUES, { env });
  await send();
  assert.match(status.textContent, /Wait a minute/);
});
