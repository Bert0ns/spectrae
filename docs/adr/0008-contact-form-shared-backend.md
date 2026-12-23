# ADR-0008: Contact form through the maintainer's existing backend

- **Status:** Accepted
- **Date:** 2026-12-22, revised 2026-12-23 (the first version used a [Cloudflare Worker](#why-the-worker-was-dropped))

## Context

The only public contact was GitHub Issues, which needs an account and is public ([#176](https://github.com/Bert0ns/spectrae/issues/176)). The website is static on GitHub Pages, so a form needs a backend that holds the mail service's key. It must cost nothing, publish no address, and not track visitors.

The maintainer's personal site, bertons.me, already has such a backend: `api/contact.ts` in its own repository, a Vercel function that sends mail through Resend. It also serves the form of another static project site.

## Decision

1. **The form in `site/contact/` posts to `https://www.bertons.me/api/contact/`.** It is a plain HTML form, without JavaScript. This repository holds no backend, key, or destination address.
2. **The backend sets the contract.** The fields are `lang` (`en`), `name` (up to 100 characters), `email` (254), `message` (2,000), and `company`, a hidden field that must stay empty. `tests/tools/test_site.py` holds the form to it.
3. **On success the backend redirects to `#sent` on the contact page,** which shows the confirmation with CSS `:target`. On an error it shows its own page.
4. **Abuse protection is the backend's:** a list of accepted origins, the hidden field, at most 5 messages in 10 minutes for one IP address, a 16 KB limit for a request, and a check for abusive language.
5. **The [privacy policy](../../site/privacy/index.html) says who handles the message.** A change to the backend that affects it needs a change here too.
6. **The form is a second way to ask for a removal** under [ADR-0007](0007-community-presets-without-confirmed-license.md). GitHub Issues stays as the alternative that does not depend on the backend.

## Why the Worker was dropped

The first version of this decision ([#185](https://github.com/Bert0ns/spectrae/pull/185)) added a Cloudflare Worker to this repository, with a proof of work in the browser. It was never deployed. It needed a new Cloudflare account and secrets to look after, and hundreds of lines of code and tests, for what a running backend already does. The existing backend only has to accept one more origin.

## Alternatives

- **The Worker:** independent of the other project, at the cost above.
- **A form service** (Formspree and the like): one more third party, with smaller free limits.
- **A `mailto:` link:** publishes the address.

## Risks

- **Dependence on another project.** A change or an outage of bertons.me can break the form, and no test here notices: `test_site.py` checks this side only, and CI sends nothing to the live backend. After a change to the form or the backend, send one message by hand.
- **Shared limits.** The limit for one IP address counts messages from all the sites that use the backend. They also share one Resend quota (100 emails a day and 3,000 a month [on the free plan](https://resend.com/docs/knowledge-base/account-quotas-and-limits)), so spam through any of them can stop them all until the quota resets. The sender then sees an error page and can use GitHub Issues.
- **The accepted origin is wider than this site.** An origin has no path, so accepting cross-site posts from exactly `https://bert0ns.github.io` accepts them from every GitHub Pages site of the account that has no domain of its own. All of them belong to the maintainer. Other sites stay refused.
- **The origin check stops other websites, not programs,** which can send any header. Against those only the hidden field, the rate limit, and the language check are left, without the first version's proof of work.
- **A long message can be refused although the page accepts it.** Outside the Latin alphabet a character takes up to 9 bytes in the request, so fewer than 2,000 can pass the 16 KB limit. The backend also counts a line break as two characters and the browser as one.
- The message passes through Vercel, Resend, and the maintainer's mail provider. The privacy policy says what they keep.
