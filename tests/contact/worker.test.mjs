// The contact form's Worker (contact/src/form.js). Run by ./x check, or: node --test tests/contact/*.test.mjs
import assert from "node:assert/strict";
import { test } from "node:test";

import { MAX_BODY_BYTES, MAX_CLOCK_SKEW_MS } from "../../contact/src/form.js";
import { ORIGIN, environment, fakeResend, limiter, post, withWork } from "./fakes.mjs";

const FIELDS = { name: "Ada", email: "ada@visitor.example", message: "Please remove that visual." };

async function outcome(response) {
  return { status: response.status, ...(await response.json()) };
}

test("sends one plain-text mail that answers to the visitor", async (t) => {
  const sent = fakeResend(t);
  const response = await post(environment(), withWork(FIELDS));
  assert.deepEqual(await outcome(response), { status: 200, ok: true });
  assert.equal(response.headers.get("Access-Control-Allow-Origin"), ORIGIN);
  assert.equal(sent.length, 1);
  assert.deepEqual(sent[0].mail, {
    from: "Spectrae contact form <onboarding@resend.dev>",
    to: ["maintainer@inbox.example"],
    reply_to: "ada@visitor.example",
    subject: "Spectrae website message",
    text: "Name: Ada\nReply to: ada@visitor.example\n\nPlease remove that visual.\n",
  });
  assert.equal(sent[0].headers.Authorization, "Bearer re_test_placeholder");
  assert.ok(sent[0].headers["User-Agent"]);
});

test("takes the From address from the configuration", async (t) => {
  const sent = fakeResend(t);
  await post(environment({ FROM_ADDRESS: "Form <form@domain.example>" }), withWork(FIELDS));
  assert.equal(sent[0].mail.from, "Form <form@domain.example>");
});

test("asks Resend with the same idempotency key for the same mail only", async (t) => {
  const sent = fakeResend(t);
  const env = environment();
  await post(env, withWork(FIELDS));
  await post(env, withWork({ ...FIELDS, time: Date.now() - 1000 }));
  await post(env, withWork({ ...FIELDS, message: "Something else entirely." }));
  const keys = sent.map((s) => s.headers["Idempotency-Key"]);
  assert.equal(keys[0], keys[1]);
  assert.notEqual(keys[0], keys[2]);
});

test("cleans the fields and keeps the message's lines", async (t) => {
  const sent = fakeResend(t);
  const data = withWork({ name: "  ", email: " ada@visitor.example ", message: "\r\n First line\r\n\tsecond line \r\n" });
  assert.equal((await post(environment(), data)).status, 200);
  assert.equal(sent[0].mail.text, "Name: (not given)\nReply to: ada@visitor.example\n\nFirst line\n\tsecond line\n");
});

test("refuses values that could reach a mail header or add a recipient", async (t) => {
  const sent = fakeResend(t);
  const bad = {
    email: [
      "ada@visitor.example\r\nBcc: x@other.example",
      "ada@visitor.example, x@other.example",
      "Ada <ada@visitor.example>",
      "ada@visitor.example;x@other.example",
      "ada@localhost",
      "not an address",
      `${"a".repeat(65)}@visitor.example`,
      "",
    ],
    name: ["Ada\r\nBcc: x@other.example", "Ada\u2028Bcc", "a".repeat(81)],
    message: ["too short", "a".repeat(5001), "a null \u0000 byte in here", "an escape \u001b[31m in here"],
  };
  for (const [field, values] of Object.entries(bad)) {
    for (const value of values) {
      const data = withWork({ ...FIELDS, [field]: value });
      assert.deepEqual(await outcome(await post(environment(), data)), { status: 400, ok: false, error: "invalid", field });
    }
  }
  assert.equal(sent.length, 0);
});

test("takes exactly the form's fields and types", async (t) => {
  const sent = fakeResend(t);
  const good = withWork(FIELDS);
  const { message, ...missing } = good;
  const bodies = [
    "not json", "null", "[]", '"text"', missing,
    { ...good, bcc: "x@other.example" },
    { ...good, message: [message] },
    { ...good, nonce: "1" },
    { ...good, time: -1 },
  ];
  for (const body of bodies) {
    assert.equal((await post(environment(), body)).status, 400);
  }
  assert.equal((await post(environment(), good, { headers: { "Content-Type": "text/plain" } })).status, 415);
  assert.equal(sent.length, 0);
});

test("stops reading a body over the limit, whatever length it claims", async (t) => {
  const sent = fakeResend(t);
  const huge = JSON.stringify({ message: "a".repeat(MAX_BODY_BYTES) });
  assert.equal((await post(environment(), huge)).status, 413);
  assert.equal((await post(environment(), huge, { headers: { "Content-Length": "10" } })).status, 413);
  assert.equal(sent.length, 0);
});

test("fits the longest message the form accepts", async (t) => {
  fakeResend(t);
  const data = withWork({ ...FIELDS, message: "€".repeat(5000) });
  assert.equal((await post(environment(), data)).status, 200);
});

test("refuses a filled honeypot, missing work, and an old or future time", async (t) => {
  const sent = fakeResend(t);
  const good = withWork(FIELDS);
  const bodies = [
    withWork({ ...FIELDS, website: "https://spam.example" }),
    { ...good, message: "Changed after the work was done." },
    withWork({ ...FIELDS, time: Date.now() - MAX_CLOCK_SKEW_MS - 1000 }),
    withWork({ ...FIELDS, time: Date.now() + MAX_CLOCK_SKEW_MS + 1000 }),
  ];
  for (const body of bodies) {
    assert.deepEqual(await outcome(await post(environment(), body)), { status: 400, ok: false, error: "spam" });
  }
  assert.equal(sent.length, 0);
});

test("answers only the site's origin", async (t) => {
  const sent = fakeResend(t);
  const data = withWork(FIELDS);
  for (const origin of ["https://other.example", `${ORIGIN}.other.example`, "null", ""]) {
    for (const method of ["POST", "OPTIONS"]) {
      const response = await post(environment(), data, { origin, method });
      assert.equal(response.status, 403);
      assert.equal(response.headers.get("Access-Control-Allow-Origin"), null);
    }
  }
  assert.equal((await post(environment({ ALLOWED_ORIGIN: undefined }), data)).status, 403);
  assert.equal(sent.length, 0);

  const preflight = await post(environment(), null, { method: "OPTIONS" });
  assert.equal(preflight.status, 204);
  assert.equal(preflight.headers.get("Access-Control-Allow-Origin"), ORIGIN);
  assert.equal(preflight.headers.get("Access-Control-Allow-Headers"), "Content-Type");
  assert.equal((await post(environment(), null, { method: "GET" })).status, 405);
});

test("limits each client, and then everyone together", async (t) => {
  const sent = fakeResend(t);
  const data = withWork(FIELDS);
  const perClient = environment({ CLIENT_LIMIT: limiter(1) });
  assert.equal((await post(perClient, data)).status, 200);
  assert.deepEqual(await outcome(await post(perClient, data)), { status: 429, ok: false, error: "rate_limited" });
  assert.deepEqual(perClient.CLIENT_LIMIT.keys, ["192.0.2.1", "192.0.2.1"]);

  const everyone = environment({ TOTAL_LIMIT: limiter(0) });
  assert.equal((await post(everyone, data)).status, 429);
  assert.equal(sent.length, 1);
});

test("a refused message does not use up everyone's share", async (t) => {
  fakeResend(t);
  const env = environment();
  await post(env, { ...(withWork(FIELDS)), website: "filled" });
  assert.equal(env.TOTAL_LIMIT.keys.length, 0);
});

test("sends nothing until it is fully configured", async (t) => {
  const sent = fakeResend(t);
  t.mock.method(console, "error", () => {});
  for (const name of ["RESEND_API_KEY", "CONTACT_TO_ADDRESS", "CLIENT_LIMIT", "TOTAL_LIMIT"]) {
    const response = await post(environment({ [name]: undefined }), withWork(FIELDS));
    assert.deepEqual(await outcome(response), { status: 503, ok: false, error: "unavailable" });
  }
  assert.equal(sent.length, 0);
});

test("reports a failed send and logs nothing the visitor wrote", async (t) => {
  const logged = [];
  for (const method of ["log", "info", "warn", "error", "debug"]) {
    t.mock.method(console, method, (...args) => logged.push(args.join(" ")));
  }
  const refusals = [
    () => Response.json({ name: "validation_error", message: "to maintainer@inbox.example" }, { status: 403 }),
    () => Response.json({ name: "daily_quota_exceeded" }, { status: 429 }),
    () => new Response("<html>", { status: 500 }),
    () => { throw new TypeError("network down"); },
  ];
  for (const answer of refusals) {
    fakeResend(t, answer);
    const response = await post(environment(), withWork(FIELDS));
    assert.deepEqual(await outcome(response), { status: 502, ok: false, error: "send_failed" });
  }
  assert.equal(logged.length, refusals.length);
  assert.doesNotMatch(logged.join("\n"), /ada|visitor|Please|inbox|re_test/i);
});

test("the entry module exports the handler only, as the Workers runtime demands", async () => {
  const entry = await import("../../contact/src/index.js");
  assert.deepEqual(Object.keys(entry), ["default"]);
  assert.equal(typeof entry.default.fetch, "function");
});
