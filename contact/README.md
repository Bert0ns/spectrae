# Contact form backend

A Cloudflare Worker that mails the website's contact form to the maintainer through Resend. Why it is built this way: [ADR-0008](../docs/adr/0008-contact-form-cloudflare-resend.md). Both services have a free plan, and no domain is needed.

The form is off until you do this. You need Node.js 22.19 or newer and Python 3.

## 1. Accounts

1. Open a [Resend](https://resend.com) account **with the email address that should receive the messages**: the shared sender `onboarding@resend.dev` delivers only there.
2. In Resend, under **API Keys**, create a key with **Sending access**.
3. Open a free [Cloudflare](https://dash.cloudflare.com/sign-up) account.

## 2. Deploy the Worker

From the repository:

```sh
git fetch origin
git switch -c feat/176-enable-contact-form origin/master
cd contact
npx wrangler@4 login
npx wrangler@4 deploy
npx wrangler@4 secret put RESEND_API_KEY        # paste the key when asked
npx wrangler@4 secret put CONTACT_TO_ADDRESS    # the address of your Resend account
cd ..
```

The first deploy asks you to choose a `workers.dev` subdomain. It ends up in the public page, so pick one without your name. `deploy` prints the Worker's address. Never write the key or your address into a file of the repository.

## 3. Turn the form on and test it

```sh
python3 contact/enable.py https://spectrae-contact.<your-subdomain>.workers.dev
(cd contact && npx wrangler@4 deploy --var ALLOWED_ORIGIN:http://localhost:8000)
python3 -m http.server 8000 --bind 127.0.0.1 --directory site
```

Open <http://localhost:8000/contact/>, send yourself a message, and check the inbox (and the spam folder) and that **Reply** goes to the address you typed. Stop the server with Ctrl+C, then let only the real website call the Worker again:

```sh
(cd contact && npx wrangler@4 deploy)
```

## 4. Publish

Read the new text in `site/privacy/index.html`: it promises what you do with the messages. Then:

```sh
./x check
git commit -am "feat: turn the contact form on"
git push -u origin HEAD
gh pr create --fill --body "Closes #176"
```

Merging publishes the page and the privacy text together. Send one more message from <https://bert0ns.github.io/spectrae/contact/>.

## Later

- **Errors:** `npx wrangler@4 tail` (in `contact/`) shows them live, for example `resend refused 403 validation_error` when the address is not the Resend account's. Messages are never logged.
- **Your own domain:** verify it in Resend, then `npx wrangler@4 secret put FROM_ADDRESS` with a value such as `Spectrae <contact@your-domain.example>`.
- **Turn it off:** revert the commit from step 3, and run `npx wrangler@4 delete` in `contact/`.

## Tests

`./x check` runs `tests/contact/` with Node's test runner, against a fake Resend. There is nothing to install. Alone: `node --test tests/contact/*.test.mjs`.
