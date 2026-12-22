// A fake Resend and fake rate limiters: no test touches the network.
import { createHash } from "node:crypto";

import { WORK_BITS, handle } from "../../contact/src/form.js";

export const ORIGIN = "https://site.example";
export const ENDPOINT = "https://contact.example/";

export function limiter(allowed = Infinity) {
  const keys = [];
  return { keys, limit: async ({ key }) => ({ success: keys.push(key) <= allowed }) };
}

export function environment(overrides) {
  return {
    ALLOWED_ORIGIN: ORIGIN,
    RESEND_API_KEY: "re_test_placeholder",
    CONTACT_TO_ADDRESS: "maintainer@inbox.example",
    CLIENT_LIMIT: limiter(),
    TOTAL_LIMIT: limiter(),
    ...overrides,
  };
}

/** Replaces fetch with Resend; every other address is an error. Returns the mails it was asked to send. */
export function fakeResend(t, answer = () => Response.json({ id: "1" })) {
  const sent = [];
  t.mock.method(globalThis, "fetch", async (url, init) => {
    if (url !== "https://api.resend.com/emails") throw new Error(`unexpected request: ${url}`);
    sent.push({ headers: init.headers, mail: JSON.parse(init.body) });
    return answer();
  });
  return sent;
}

/** A submission as the page makes it, with the work done (synchronously, so it is quick). */
export function withWork(fields) {
  const data = { name: "", website: "", time: Date.now(), ...fields, nonce: 0 };
  const sha256 = (text) => createHash("sha256").update(text).digest();
  const digest = sha256(JSON.stringify([data.time, data.name, data.email, data.message])).toString("hex");
  while (sha256(`${digest}.${data.nonce}`).readUInt32BE(0) >>> (32 - WORK_BITS) !== 0) data.nonce++;
  return data;
}

export function post(env, body, { origin = ORIGIN, headers, method = "POST" } = {}) {
  return handle(
    new Request(ENDPOINT, {
      method,
      headers: { Origin: origin, "Content-Type": "application/json", "CF-Connecting-IP": "192.0.2.1", ...headers },
      body: method === "POST" ? (typeof body === "string" ? body : JSON.stringify(body)) : undefined,
    }),
    env,
  );
}
