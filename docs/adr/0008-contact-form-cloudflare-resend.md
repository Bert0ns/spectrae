# ADR-0008: Contact form through a Cloudflare Worker and Resend

- **Status:** Accepted
- **Date:** 2026-12-22

## Context

The only public contact was GitHub Issues, which needs an account and is public ([#176](https://github.com/Bert0ns/spectrae/issues/176)). The website is static on GitHub Pages, so a form needs a backend that holds the mail service's key. It must cost nothing, publish no address, and not track visitors, and the project has no domain of its own.

## Decision

1. **A Cloudflare Worker ([`contact/`](../../contact/)) receives the form and sends it with Resend's API.** The page `site/contact/` posts JSON to it. The API key and the destination are Worker secrets.
2. **The sender is Resend's `onboarding@resend.dev`,** which needs no domain and [delivers only to the address of the Resend account](https://resend.com/docs/knowledge-base/403-error-resend-dev-domain). That is all this form needs, so the account must be opened with the address that receives the messages. The secret `FROM_ADDRESS` replaces the sender once a domain is verified. Resend describes the shared domain as being for testing, so it may stop working for this; a verified domain is the fallback.
3. **Mail is plain text with a fixed subject.** The visitor's address goes into `Reply-To` and must be one plain ASCII address, so no input can add a header or a recipient. The Worker takes exactly the form's fields, within size limits.
4. **Abuse protection, without tracking:**
   - The Worker answers only the site's origin.
   - A hidden field (honeypot) catches programs that fill in everything.
   - A proof of work: the browser finds a number whose SHA-256 with the message starts with 15 zero bits, a moment of work for a visitor's device. No third party, cookie, or fingerprint, unlike a CAPTCHA.
   - Cloudflare's [rate limiting binding](https://developers.cloudflare.com/workers/runtime-apis/bindings/rate-limit/): 5 requests a minute for one IP address, and 5 mails a minute for everyone.
   - An `Idempotency-Key` made from the mail, so a repeat within 24 hours is not sent twice.
5. **Nothing is stored or logged.** The Worker has no database, Cloudflare's observability is off, and an error logs only Resend's status and error code.
6. **The form is off until the owner deploys the Worker.** With no address in `data-endpoint` the page offers only GitHub Issues. `contact/enable.py` sets the address and, in the same change, adds the form to the privacy policy, the README, and the notices. From then on the form is a second way to ask for a removal under [ADR-0007](0007-community-presets-without-confirmed-license.md).

## Free plan limits

Read in the official documentation on 2026-12-22.

| Service | Limit |
| --- | --- |
| [Cloudflare Workers Free](https://developers.cloudflare.com/workers/platform/limits/) | 100,000 requests a day, 10 ms CPU time and 50 subrequests a request |
| [Resend Free](https://resend.com/docs/knowledge-base/account-quotas-and-limits) | 100 emails a day and 3,000 a month (UTC days, received mail counts too), 10 API requests a second |
| [Resend retention](https://resend.com/docs/knowledge-base/account-quotas-and-limits) | Email content, events, and logs kept 30 days |

Neither service charges when a free limit is reached: requests fail, and the page points at GitHub Issues. The rate limiting documentation does not say which plans have the binding; it is commonly reported to work on Workers Free, and the first deploy confirms it.

## Alternatives

- **A form service** (Formspree and the like): no code, but a third party with smaller free limits that publishes the form's address to any script.
- **Cloudflare Email Routing:** needs a domain on Cloudflare.
- **Turnstile:** a stronger bot check, but it loads a third-party script on a site that loads none.
- **A `mailto:` link:** publishes the address.

## Risks

- The proof of work and the honeypot stop generic spam bots, not someone who targets this form. The rate limit is per Cloudflare location and approximate, so a determined sender can fill the day's 100 emails; the form then fails until midnight UTC.
- Many people behind one address share its limit.
- The message passes through Cloudflare and Resend, and Resend keeps it for 30 days.
