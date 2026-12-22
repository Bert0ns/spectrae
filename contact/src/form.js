// Takes a message from the website's contact form and mails it to the maintainer through Resend.
// Setup: contact/README.md. Decisions: docs/adr/0008. Never log anything a visitor wrote.

export const MAX_BODY_BYTES = 32 * 1024;
export const WORK_BITS = 15; // site/contact.js does the same work.
export const MAX_CLOCK_SKEW_MS = 60 * 60 * 1000;

const RESEND_URL = "https://api.resend.com/emails";
// Resend's shared sender. It delivers only to the address of the Resend account itself.
const DEFAULT_FROM = "Spectrae contact form <onboarding@resend.dev>";
const SUBJECT = "Spectrae website message"; // Fixed: nothing a visitor writes goes into a header.
const FIELDS = ["name", "email", "message", "website", "time", "nonce"];
// Stricter than the RFCs: one plain ASCII address, so it cannot add recipients or headers.
const EMAIL = /^[A-Za-z0-9.!#$%&'*+/=?^_`{|}~-]{1,64}@(?:[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?\.)+[A-Za-z]{2,63}$/;
const CONTROL = /[\x00-\x1f\x7f-\x9f\u2028\u2029]/;
const CONTROL_EXCEPT_TAB_AND_NEWLINE = /[\x00-\x08\x0b-\x1f\x7f-\x9f]/;

async function sha256(text) {
  return crypto.subtle.digest("SHA-256", new TextEncoder().encode(text));
}

const hex = (buffer) => Array.from(new Uint8Array(buffer), (b) => b.toString(16).padStart(2, "0")).join("");

/** The spam check: a nonce whose hash with the message starts with WORK_BITS zero bits. */
export async function hasWork({ time, name, email, message, nonce }) {
  const digest = hex(await sha256(JSON.stringify([time, name, email, message])));
  const hash = await sha256(`${digest}.${nonce}`);
  return new DataView(hash).getUint32(0) >>> (32 - WORK_BITS) === 0;
}

/** The body as text, or null when it is longer than the limit. */
async function readBody(request) {
  if (Number(request.headers.get("Content-Length")) > MAX_BODY_BYTES) return null;
  const chunks = [];
  let size = 0;
  for await (const chunk of request.body ?? []) {
    size += chunk.byteLength;
    if (size > MAX_BODY_BYTES) return null;
    chunks.push(chunk);
  }
  return new Blob(chunks).text();
}

/** The submitted fields, or null when the body is not exactly what the form sends. */
function parse(body) {
  let data;
  try {
    data = JSON.parse(body);
  } catch {
    return null;
  }
  if (data === null || typeof data !== "object" || Array.isArray(data)) return null;
  if (Object.keys(data).some((key) => !FIELDS.includes(key))) return null;
  if (["name", "email", "message", "website"].some((key) => typeof data[key] !== "string")) return null;
  if (["time", "nonce"].some((key) => !Number.isSafeInteger(data[key]) || data[key] < 0)) return null;
  return data;
}

/** The first field that is not acceptable, else the cleaned values. */
function validate(data) {
  const name = data.name.trim();
  const email = data.email.trim();
  const message = data.message.replace(/\r\n?/g, "\n").trim();
  if (name.length > 80 || CONTROL.test(name)) return { field: "name" };
  if (email.length > 254 || !EMAIL.test(email)) return { field: "email" };
  if (message.length < 10 || message.length > 5000 || CONTROL_EXCEPT_TAB_AND_NEWLINE.test(message)) {
    return { field: "message" };
  }
  return { name, email, message };
}

async function send(env, { name, email, message }) {
  const body = JSON.stringify({
    from: env.FROM_ADDRESS || DEFAULT_FROM,
    to: [env.CONTACT_TO_ADDRESS],
    reply_to: email,
    subject: SUBJECT,
    text: `Name: ${name || "(not given)"}\nReply to: ${email}\n\n${message}\n`,
  });
  try {
    const response = await fetch(RESEND_URL, {
      method: "POST",
      headers: {
        Authorization: `Bearer ${env.RESEND_API_KEY}`,
        "Content-Type": "application/json",
        // Resend sends the same mail once in 24 hours, however often it is asked.
        "Idempotency-Key": `contact/${hex(await sha256(body))}`,
        "User-Agent": "spectrae-contact-form", // Resend refuses a request without one.
      },
      body,
      signal: AbortSignal.timeout(10_000),
    });
    if (response.ok) return true;
    // Only the error's code: Resend's error text can quote addresses.
    const error = await response.json().catch(() => null);
    console.error("resend refused", response.status, String(error?.name).slice(0, 64));
  } catch (error) {
    console.error("resend unreachable", error.name);
  }
  return false;
}

export async function handle(request, env) {
  const origin = request.headers.get("Origin");
  // A browser sets Origin itself, so another website cannot use this from its visitors.
  if (!env.ALLOWED_ORIGIN || origin !== env.ALLOWED_ORIGIN) {
    return Response.json({ ok: false, error: "forbidden" }, { status: 403 });
  }
  const cors = { "Access-Control-Allow-Origin": origin, Vary: "Origin" };
  const reply = (status, error, extra) =>
    Response.json({ ok: !error, error, ...extra }, { status, headers: cors });

  if (request.method === "OPTIONS") {
    return new Response(null, {
      status: 204,
      headers: {
        ...cors,
        "Access-Control-Allow-Methods": "POST",
        "Access-Control-Allow-Headers": "Content-Type",
        "Access-Control-Max-Age": "86400",
      },
    });
  }
  if (request.method !== "POST") return reply(405, "method");
  if (!request.headers.get("Content-Type")?.startsWith("application/json")) return reply(415, "invalid");
  if (!env.RESEND_API_KEY || !env.CONTACT_TO_ADDRESS || !env.CLIENT_LIMIT || !env.TOTAL_LIMIT) {
    console.error("not configured");
    return reply(503, "unavailable");
  }

  const client = request.headers.get("CF-Connecting-IP") ?? "unknown";
  if (!(await env.CLIENT_LIMIT.limit({ key: client })).success) return reply(429, "rate_limited");

  const body = await readBody(request);
  if (body === null) return reply(413, "too_large");
  const data = parse(body);
  if (!data) return reply(400, "invalid");
  // The honeypot: a field people do not see. Refused out loud, in case a browser filled it.
  if (data.website !== "") return reply(400, "spam");
  const mail = validate(data);
  if (mail.field) return reply(400, "invalid", { field: mail.field });
  if (Math.abs(Date.now() - data.time) > MAX_CLOCK_SKEW_MS || !(await hasWork(data))) {
    return reply(400, "spam");
  }
  // Counted only here, so refused requests cannot use up everybody's share.
  if (!(await env.TOTAL_LIMIT.limit({ key: "all" })).success) return reply(429, "rate_limited");

  return (await send(env, mail)) ? reply(200) : reply(502, "send_failed");
}
