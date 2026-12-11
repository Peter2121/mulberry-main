# OAuth2 authentication: implementation plan

*Written 2026-11-25. Not implemented yet: no code exists. It is based on the
research report `reports/OAuth2 for Mulberry mail client.md` (the decisions
and their reasons) and on the notes in `research_notes/OAuth2 for Mulberry
mail client/` (code analysis with file and line references). The
registration guides for the test accounts are in `docs/oauth2/`. Microsoft Graph
(Microsoft 365 calendar and contacts) is **not** part of this plan; it gets
its own plan later, on top of the token engine built here.*

## 1. Goal and scope

Mulberry signs in to mail servers with OAuth2 instead of a password where the
provider requires or offers it.

| In scope | Out of scope (later plans) |
|---|---|
| IMAP, SMTP, POP3, ManageSieve with SASL XOAUTH2 and OAUTHBEARER | Microsoft Graph (Microsoft 365 / Outlook.com calendar and contacts, `sendMail`) |
| CalDAV and CardDAV with `Authorization: Bearer` (Google calendar and contacts) | A project-owned, Google-verified client ID |
| Providers: Google (bring your own client ID), Microsoft (personal and work), Yahoo (only if Yahoo grants mail access), Yandex, Mail.ru, Zoho (table entries, untested here) | LDAP, ACAP, IMSP with OAuth2 |
| Sign-in in the system browser (authorization code + PKCE, loopback redirect), device code, paste-the-URL fallback | Embedded browser; an external token command (moved to `NICETOHAVE.md`, N1, on 2026-12-11) |
| Secrets (passwords, refresh tokens, client secrets) in the system keyring (Secret Service through libdbus-1, task 2.4) or in Mulberry's encrypted keyring, chosen when no keyring is found at start (2.5) | The libsecret, KWallet and Qt keychain libraries; macOS and Windows system stores (notes only, for the FLTK port) |

### Decisions already taken (report)

- **Built into Mulberry** as a fourth authenticator type (`eOAuth2`, class
  `CAuthenticatorOAuth2`), not as a SASL plugin. The plugin interface passes
  credentials in 256-byte buffers, and HTTP clients never use plugins.
- **Toolkit-independent core** in `Libraries/OAuth2`, with a command-line
  test tool, as for the HTML viewer (`Libraries/HTMLView`, `html2png`). The
  FLTK rewrite reuses it unchanged.
- **Sign-in flow:** authorization code + PKCE (S256), the system browser, and
  a one-shot listener on the loopback address (RFC 8252). Fallbacks: device
  code (Microsoft), paste the final URL. (An external token command was
  planned too, task 6.3; moved to `NICETOHAVE.md`, N1, on 2026-12-11.)
- **SASL:** XOAUTH2 and OAUTHBEARER, implemented in Mulberry's own protocol
  code; not Cyrus SASL (KMail's plugin problems: report, KMail section).
- **No new link-time packages:**
  - libcurl, already linked for the HTML viewer, becomes a general
    dependency;
  - OpenSSL and libsodium are already required;
  - one MIT JSON library is vendored: nlohmann/json, also for Graph later
    (decision D1).
- **Secrets:** refresh tokens in the keyring chosen by the user, the system
  keyring or Mulberry's libsodium keyring (`.keyring`), never in the
  preferences file. Access tokens stay in memory only.
- **No password in the preferences file, ever (decided 2026-11-25, required).**
  Today "Save password" writes account passwords into `preferences.mbp`,
  only scrambled with a fixed key. A client that does this would never be
  accepted by the large providers. Tasks 2.6, 2.7 and 2.9 stop it for every account
  type, not only for OAuth2, and move the passwords already saved into the
  keyring.
- **Google: bring your own client ID** (the developer's own Google Cloud
  project), so that tests do not use up a shared project's 100-user cap.
- **Minimal GUI change:**
  - one "OAuth2" item in the authentication popup, with a small panel;
  - one sign-in dialog;
  - nothing else in the windows, since the GUI will be rewritten with FLTK.

## 2. Test accounts and what they can test

| Code | Account | Registration | Account-side preparation |
|---|---|---|---|
| **G** | Google, personal (Gmail) | Own Google Cloud project in **Personal mode**, Desktop client (`docs/oauth2/register-google.md`) | Nothing for IMAP (always on since 2025); POP enabled for the POP test; a test calendar and test contacts |
| **MP** | Microsoft, personal (Outlook.com) | The Mulberry test app, "any Entra ID tenant + personal Microsoft accounts" (`docs/oauth2/register-microsoft.md`). A personal account alone can no longer register apps: the app lives in the Default Directory of an Azure free account opened with the personal Microsoft account (chosen 2026-11-25) | **IMAP and POP are off by default** on Outlook.com: turn them on in Settings → Mail → Forwarding and IMAP |
| **MW** (**dropped 2026-12-07**, see below) | Microsoft 365, work | The same app registration, which lives outside the work tenant | IMAP, POP and authenticated SMTP enabled for the mailbox (admin). **Admin consent is probably needed**: the default managed consent policy forbids users to consent to `IMAP.AccessAsUser.All` and `POP.AccessAsUser.All`. As the app is not in the work tenant, the admin grants it through the admin-consent URL of the guide, not the portal button |
| **Y** (later) | Yahoo, personal, free | Yahoo app; mail scopes only after Yahoo approves (`docs/oauth2/register-yahoo.md`). The account works with OAuth2 in Thunderbird only because Mozilla is an approved Yahoo partner, with its own client ID and a redirect Yahoo set for it; Mulberry may not reuse them. Evolution (approved in 2021) and Alpine also use their own registrations; KMail uses app passwords (checked 2026-11-27, `register-yahoo.md`) | App password for the regression tests |

**MW dropped (decided 2026-12-07).** The tenant's administrator refused the
admin consent: after a mailbox of the organisation was compromised, access to
its mailboxes is restricted (the sign-in from Mulberry had ended with
AADSTS65004). So there is no MW catch-up: the tasks' MW checks are not run,
and the MW column of section 8 is closed. Microsoft is checked with MP only;
what only a work tenant shows stays untested (admin consent and its errors
AADSTS90094/90095/65004, SMTP AUTH turned off for the tenant or the mailbox,
`5.7.139`, tenant-specific `tenant` values). The rows below and the tasks'
"live" checks that still name MW are kept as written, for the record.

**MW and Y later (decided 2026-11-25; MW dropped since, above).** The work
account waits for the admin consent and the mailbox settings (task 0.3);
Yahoo is configured later (task 0.4). Until then:

- the work starts with **G and MP only**;
- a task is done when its checks with G and MP pass. Its MW and Y checks
  are marked "later" in section 8 and run as a catch-up once the account is
  ready, at the latest before stage 9;
- the MW catch-up covers the tasks whose live checks name MW: 1.6–1.8, 3.4,
  4.1–4.5, 6.1 and 6.4;
- the Y catch-up covers the regression with an app password (0.4, 0.5) and
  stage 7;
- the regression rule of section 3 ("every existing account works exactly as
  before") is checked meanwhile with the developer's existing accounts.

Expected coverage (✓ testable, — not offered by the provider, ? depends on
approval or settings):

| | IMAP | SMTP | POP3 | Sieve | CalDAV | CardDAV | Device code |
|---|---|---|---|---|---|---|---|
| G | ✓ | ✓ | ✓ | — | ✓ | ✓ | — (not for mail scopes) |
| MP | ✓ | ✓ | ✓ | — | — (Graph) | — (Graph) | ✓ |
| MW (dropped 2026-12-07) | — | — | — | — | — | — | — |
| Y | ? | ? | ? | — | — | — | — |
| Y with app password | ✓ regression of PLAIN/LOGIN | ✓ | ✓ | — | — | — | — |

ManageSieve with OAuth2 has no test server among these accounts (task 4.6).

## 3. Rules for every task

- **Branch `oauth2`**, created from `master`. One task, one commit; each task
  is reviewed and committed by the developer before the next starts.
- **After every task the build and the program stay correct:**
  - a full build from a clean tree with `scripts/build-freebsd.sh`. (Until
    2026-11-27 also with `-n`, `--disable-html-viewer`; that variant was
    dropped, the HTML viewer is always built. OAuth2 still must not depend on
    it: libcurl is checked and linked outside the viewer's part of the
    build);
  - Mulberry starts. Every existing account, all of them using passwords,
    certificates or plugins, works exactly as before;
  - existing preference files load unchanged, and a preference file saved
    without OAuth2 accounts is unchanged.
- **Unfinished paths fail cleanly.** Until a protocol supports OAuth2,
  choosing OAuth2 for it gives a clear error ("OAuth2 is not supported for
  POP3 yet"), never a crash or a silent fallback to a password.
- **The core knows nothing about JX or Mulberry.** `Libraries/OAuth2` is
  compiled without Mulberry's prefix header. It knows HTTP (libcurl), JSON,
  sockets and the browser launch. It talks to its host through callbacks:
  - opening a URL;
  - showing a message or a device code;
  - storing and reading a secret;
  - logging.
- **No secret is ever written to the preferences file.** This covers
  passwords, refresh tokens and per-account OAuth2 client secrets. They go to
  the secret store (2.3–2.5), or stay in memory when the user declines a
  keyring. Every task that adds a stored setting checks this.
- **Tokens never appear in logs**, not even with "Show Authentication Details".
  - Tokens, authorization codes, PKCE verifiers and client secrets are
    replaced by `<redacted N bytes>`.
  - Every task that adds logging checks this.
- **Two kinds of checks:**
  - *Offline*, in `gmake -C Libraries/OAuth2 check`, against a local mock
    server (Python, like `Libraries/HTMLView/tests/fetch-server.py`). It
    needs no network and no account.
  - *Live*, by hand, with the accounts of section 2. Each task names the
    accounts.
- **Test credentials stay out of git.** The client IDs and secrets used for
  testing go into the user's provider file,
  `~/.config/mulberry/oauth2-providers.conf.json` (section 7). Mulberry and the
  test tool both read it, so no separate test file is needed. The state of each
  test account (consent, mailbox settings) is noted in this plan's section 8.
  Real `.eml` samples, logs with headers and token files are git-ignored.
- **No hard-coded product name.** Mulberry will at some point become a
  separate fork with another name, keeping the same copyright and licence.
  - **One application identity:** a single structure, filled from one build
    setting (`configure`), gives:
    - the application name, used in dialogs, on the browser's "you can close
      this window" page, and in log lines;
    - the version;
    - the HTTP `User-Agent` of token requests: neutral by default, like the
      image fetcher's `Mozilla/5.0`;
    - the configuration folders: `${sysconfdir}/<app>/` for the system file and
      `~/.config/<app>/` for the user's files (section 7);
    - the prefix of keyring entries.
  - **The core library contains no product name.** `Libraries/OAuth2`,
    namespace `oauth2`, takes the identity from its host.
  - **The name on the consent page** comes from the provider registration,
    not from the code: a fork registers its own applications under its own
    name.
  - Paths such as `~/.config/mulberry/` and `~/.mulberry/` in this plan mean
    "the identity's folder", whose value today is `mulberry`.
- **Asynchronous code follows `ASYNC-HARMONIZATION-PLAN.md`** (decided
  2026-11-29). Background work, waits for the user, posting to the main thread
  and cancellation use the C++26 `std::execution` model (senders,
  schedulers, stop tokens, async scopes) through the `mx::` header, never GUI
  toolkit primitives outside the GUI layer, and not Async++. No new
  `CTask...` class, `std::thread`, `ACE_Thread::spawn` or
  `std::atomic<bool>*` cancel flag. Code written before this rule (stage 1,
  task 2.4b) is converted by tasks H4–H10 of that plan.
- **Sizes:** S = up to half a day, M = 1–2 days, L = 3–5 days.

## 4. Stages

### Stage 0: preparation (no code)

| # | Task | Check | Size |
|---|---|---|---|
| 0.1 | **Google:**<br>• a **Personal-mode** project (only the creator's account can sign in; no warning screen, no 100-user cap, no 7-day expiry; the choice is permanent);<br>• client of type **Desktop app**; its secret is shown only once;<br>• Gmail, CalDAV and CardDAV/People APIs enabled;<br>• scopes `https://mail.google.com/`, `…/auth/calendar`, `…/auth/carddav` declared.<br>An External project in Testing is created only for task 4.3 (`docs/oauth2/register-google.md`) | client ID and secret saved in the user provider file (section 7) | S |
| 0.2 | **Microsoft:**<br>• directory: **the Default Directory of an Azure free account** opened with the personal Microsoft account (decided 2026-11-25, done the same day: faster than an approval in the work tenant, which can take several days); the work tenant stays possible later;<br>• one registration for "any Entra ID tenant + personal Microsoft accounts", a public client without a secret;<br>• redirect `http://localhost`; `http://127.0.0.1` tried through the manifest;<br>• public client flows on;<br>• delegated permissions `IMAP.AccessAsUser.All`, `POP.AccessAsUser.All`, `SMTP.Send`, `offline_access`, `openid`, `email`, `profile` (`docs/oauth2/register-microsoft.md`) | application (client) ID saved in the user provider file; whether `127.0.0.1` was accepted recorded (decision D5) | S |
| 0.3 | **Accounts:**<br>• MP: IMAP and POP turned on in Outlook.com's settings;<br>• MW (**dropped 2026-12-07**, section 2; was "later"): IMAP, POP and authenticated SMTP enabled for the mailbox, and admin consent granted (through the admin-consent URL from the guide, since the app is not registered in the work tenant) unless the tenant allows user consent | answers recorded in section 8 | S (depends on the admin) |
| 0.4 | Yahoo (**later**, section 2): app created; mail access requested through Yahoo's form; app password generated for Y (`docs/oauth2/register-yahoo.md`) | request sent (answer may take long or never come); app password works with today's Mulberry (baseline) | S |
| 0.5 | Baseline: each server's advertised mechanisms recorded (`openssl s_client`, `CAPABILITY`, `EHLO`, `CAPA`) for Gmail, Outlook.com, Office 365, Yahoo (the servers answer before login, so no account is needed and this part is done now); today's Mulberry tested with Y's app password (IMAP, SMTP, POP), "Save password" left unticked (**later**, with Y) | the table "Baseline mechanisms" in section 8, used to check later stages | S |
| 0.6 | Decisions D1–D6 (section 6) taken | marked "Decided" | — |

### Stage 1: the core and its test tool (Mulberry unchanged)

All checks offline unless marked "live".

| # | Task | Check | Size |
|---|---|---|---|
| 1.1 | **Build skeleton:**<br>• `configure.in`: libcurl checked always, outside the HTML viewer block; `OAUTH2_CPPFLAGS`/`OAUTH2_LIBS` substituted; the application identity (name, configuration folder) as one `configure` setting, default `mulberry`;<br>• `Libraries/OAuth2`: own `Makefile.in`, static `libOAuth2.a` (namespace `oauth2`), built from `Libraries/Makefile`;<br>• `tools/oauth2-tool` with `--version`;<br>• `gmake check` runs an empty test;<br>• `scripts/build-freebsd.sh` checks for `curl/curl.h` also with `-n`;<br>• `.gitignore` entries | both configure variants build; Mulberry's binary and behaviour unchanged (it does not link the library yet) | M |
| 1.2 | **Vendored nlohmann/json** (`Libraries/OAuth2/thirdparty/nlohmann/json.hpp`, the single-header form, MIT, a pinned release, licence file kept). It is included only in the `.cpp` files that parse JSON, never in public headers, to limit compile time; its exceptions are caught inside the library. **Utilities:**<br>• base64url without padding;<br>• URL query and form encoding and decoding;<br>• random bytes (libsodium `randombytes_buf`);<br>• PKCE verifier and S256 challenge;<br>• `state`;<br>• redaction helper for logs | unit test `oauth2-unit` in `gmake check`: RFC 7636 appendix B vector; base64url round trips; form encoding of reserved characters | S–M |
| 1.3 | **Provider configuration (section 7):**<br>• a `Provider` struct: authorization, token, device and revocation endpoints; scopes per service (mail, calendar, contacts); redirect; PKCE; device-code support; SASL preference; client ID, secret and tenant;<br>• the system file `oauth2-providers.conf.json` in the repository (`Libraries/OAuth2/data/`), with entries `google`, `microsoft`, `yahoo`, `yandex`, `mailru`, `zoho` and no client IDs, installed by `gmake install`;<br>• loading: system file, then user file over it, then the account's own fields; ownership and permission checks of both files and folders (section 7); strict parsing and schema check; on error, a message with file, line and column;<br>• lookup by server hostname and by e-mail domain | unit tests:<br>• hostname lookup: `imap.gmail.com`, `outlook.office365.com`, `smtp-mail.outlook.com`, `imap.mail.yahoo.com`;<br>• merge order: a user `client_id` replaces nothing else;<br>• each error case of section 7 gives the expected message and position (syntax error, trailing comma, comment, duplicate key, unknown key, wrong type, missing field, non-HTTPS endpoint);<br>• permissions: a user file of mode 0644 or 0666, a foreign owner, a group-writable folder, a root-owned but group-writable system file each give the expected warning and never stop loading; the fix function brings 0644/0666 and the folder back to 0600/0700 and refuses the foreign owner;<br>• `gmake check` validates the shipped system file | M |
| 1.4 | **Token client over libcurl:**<br>• authorization-code exchange and refresh (form POST, optional client secret);<br>• parsing of `access_token`, `expires_in`, `refresh_token`, `scope`, `id_token`;<br>• errors: `error`, `error_description`, Google's `error_subtype`, Microsoft's `AADSTS` codes;<br>• refresh-token rotation: the new token replaces the old one;<br>• timeouts, TLS verification on, no cookies;<br>• redirects (a precaution, decided 2026-11-26): only 307 and 308, to https on the same host or in the provider's `redirect_domains` (Microsoft: `live.com`, `microsoft.com`; the others: none), at most 3;<br>• log callback with redaction | mock server (`tests/token-server.py`, `tests/token-tests.sh`): success; rotation; `invalid_grant`; `invalid_client`; HTTP 500; malformed JSON; slow server (timeout); redirects followed and refused; the log contains no token | M |
| 1.5 | **Loopback listener:**<br>• one-shot HTTP/1.1 server on 127.0.0.1, ephemeral port; also on ::1 when the redirect uses `localhost`, because a browser may resolve `localhost` to ::1;<br>• accepts only `GET <path>?code=…&state=…` or `?error=…`;<br>• checks `state`; ignores other requests such as `/favicon.ico`;<br>• answers with a short HTML page, closes, then stops;<br>• overall timeout (5 min) and cancellation from another thread | test script with curl: correct code; wrong `state` refused; error redirect; favicon ignored; timeout; listener not reachable from a non-loopback address | M |
| 1.6 | **Browser flow in `oauth2-tool login`:**<br>• builds the authorization URL (scopes, PKCE, `state`, `login_hint`, Google `access_type=offline` and `prompt=consent` on first sign-in);<br>• opens the browser: `xdg-open` started without a shell, then `$BROWSER`, else the URL is printed;<br>• waits for the listener, exchanges the code;<br>• prints the token type, expiry, granted scopes and the e-mail address from the ID token (the token itself only with `--show-token`);<br>• keeps the refresh token in a file (mode 0600) for the tool only;<br>• `oauth2-tool refresh` | **live:** G (BYO client), MP, MW sign in; `refresh` works; with G, unticking calendar on the consent screen shows up in the reported scopes; a mistyped client ID gives a readable error | M |
| 1.7 | **Device code in `oauth2-tool device`:** request, display of the code and URL, polling (`authorization_pending`, `slow_down`, `expired_token`, `access_denied`) | mock server: all poll answers; **live:** MP, MW | S–M |
| 1.8 | **SASL payloads and probes:**<br>• XOAUTH2 (`user=…^Aauth=Bearer …^A^A`) and OAUTHBEARER (RFC 7628 GS2 header with `a=`, `host=`, `port=`, `auth=`);<br>• decoder for the base64 JSON error challenge (`status`, `schemes`, `scope`, `openid-configuration`);<br>• `oauth2-tool imap-check` and `smtp-check`: a TLS session through libcurl (`CURLOPT_XOAUTH2_BEARER`, mechanism forced with `CURLOPT_LOGIN_OPTIONS`) that only authenticates and logs out. This checks the registrations and scopes independently of Mulberry's protocol code | unit tests: payloads match the RFC 7628 and Google examples byte for byte; error JSON parsed; **live:** IMAP and SMTP with G (XOAUTH2 and OAUTHBEARER), MP and MW (XOAUTH2); an expired or garbage token fails with a decoded error | M |

**End of stage 1:**
- Every account that can use OAuth2 has been proven, from the command line, to
  accept the registration, scopes and SASL formats.
- Mulberry itself is unchanged.

### Stage 2: secrets and preparation inside Mulberry (no visible OAuth2 yet)

| # | Task | Check | Size |
|---|---|---|---|
| 2.1 | **Redact `Authorization:` in the HTTP log.** The WebDAV request logger (`CWebDAVCalendarClient.cpp` near line 2018, and the CardDAV and WebDAV-prefs equivalents) writes full headers. This already leaks Basic credentials today | HTTP log on, a CalDAV account with a password: the header shows `<redacted>`; the rest of the log is unchanged | S |
| 2.2 | **Link `libOAuth2.a`** into Mulberry (`Linux/Makefile.in`, libcurl in Mulberry's own system libraries, not only through the HTML viewer's). Nothing calls it yet | full build from a clean tree; binary starts; libcurl in `Linux/Makefile`'s link line outside `HTMLVIEW_SYS_LIBS`, and in `ldd` | S |
| 2.3 | **Secret store API:**<br>• `CPasswordManager` gets `GetSecret`/`SetSecret`/`RemoveSecret(key)` for passwords, refresh tokens and client secrets;<br>• **one selected store**, the system keyring or the application keyring (2.5), plus a session-only memory store when the user declines both;<br>• the application keyring implements the API with keys that cannot clash with account URLs (`oauth2:<provider>:<user>`), and rewrites its file only when a value changes | existing saved passwords still load; a secret written, Mulberry restarted, secret read back; the file stays mode 0600 | M |
| 2.4 | **System keyring through the Secret Service (required; moved here from stage 6 on 2026-11-25, because the keyring choice at start needs it):**<br>• a client of the freedesktop Secret Service D-Bus API over **libdbus-1** (927 KiB installed; no GLib), served by gnome-keyring, KWallet or KeePassXC;<br>• calls: open a session (`plain` first; the encrypted `dh-ietf1024-sha256-aes128-cbc-pkcs7` session with OpenSSL as a follow-up), search, create (replace), read, delete; unlock with the provider's prompt and its `Completed` signal; on a worker thread with timeouts;<br>• **availability check:** a session bus, and a provider answering on it;<br>• item attributes: `application` = the identity's name, `type` (`password`, `oauth2-refresh-token`, `oauth2-client-secret`), then `account` (a password), `provider` and `user` (a refresh token), or `provider` and `client_id` (a client secret; added 2026-11-28); label "<app>: <type> – <account, user or client ID>";<br>• done in three steps (decided 2026-11-28): 2.4a the client (`CSecretServiceStore`, no Mulberry dependency) with automatic tests on a private bus with gnome-keyring and a tool for live checks; 2.4b the manager in Mulberry, prompts on a worker thread (the main thread keeps handling its events through `CMailControl::ProcessBusy`, and the user's cancel key dismisses the prompt; **fixed 2026-12-06:** this wait called `ProcessBusy` outside a busy scope with a context started once at application start, so a keyring call over 50 ms after the first 5 seconds left an empty "Waiting" busy dialog that could not be closed and stopped the periodic check (mail checks), and after 5 minutes every keyring wait on the main thread was cancelled at once; the wait now pumps without the busy dialog and its time limits, and the periodic check removes any busy dialog left without a busy operation), with the application identity `CAppIdentity` (section 3) and, until 2.5 chooses the store, a test switch `MULBERRY_SECRET_STORE=system|memory`; 2.4c the encrypted session (`CSecretServiceCrypto`, OpenSSL 3: DH in the RFC 2409 1024-bit group, HKDF-SHA256 to an AES-128 key, AES-128-CBC with PKCS#7 and a random IV per secret, the same choices as libsecret). **Plain sessions are disabled** (decided 2026-11-29: no known provider needs them, and secrets would be readable on the bus): a provider answering `NotSupported` is not used (`eSessionEncrypted`, the default), and a provider's invalid public key ends the attempt. The plain modes (`eSessionAuto` as a fallback, `eSessionPlain`) stay in the store, used only by the tests on the private bus. **TODO, after the GUI toolkit change, when the preferences dialog is refactored:** a preference allowing the plain session as a fallback (`eSessionAuto`), off by default, with a warning. Mulberry's start-up line and `secret-service-tool available` show the session;<br>• `configure`: libdbus-1 through pkg-config, required on Linux and BSD (`--disable-secret-service` builds without it: the system keyring is then never offered) | **live on FreeBSD** with gnome-keyring and KeePassXC (Secret Service integration on); KWallet later, in a dedicated VM (decided 2026-11-28: its dependencies are too large for the development machine):<br>• secrets stored and read back, visible with the right attributes in Seahorse or KeePassXC;<br>• locked collection: the provider's prompt appears, and Cancel is reported cleanly;<br>• 2.4c: `secret-service-tool available` reports the encrypted session with gnome-keyring and KeePassXC, and items stored before 2.4c (plain session) are read back; the tests check that items written in either kind of session read back identically in the other;<br>• no session bus or no provider: reported as "not available";<br>• no secret in any log | M–L |
| 2.5 | **Choosing the keyring at start, and the passphrase policy.** The application cannot know whether this is a first run, a reinstall, or a new system with an old home folder, so **the store is found from what exists, checked at every start**, before the preferences are loaded (they may be on a server). **Sequence decided 2026-11-29** (it replaces the record file `secret-store.conf.json` planned on 2026-11-25, dropped; the choice logic is `CSecretStoreChoice`, without GUI):<br>• **the <app> keyring file exists** (`.keyring`, today `~/.mulberry/.keyring`): it is used; only its passphrase is asked, as today (`CMulberryApp.cpp:689-698`). No question. A wrong passphrase is asked again. The dialog's buttons become OK and **Quit** (decided 2026-11-25): today Cancel continues without the keyring, which leaves every account without its password; the dialog mentions `--no-keyring` (2.8);<br>• **built without the system keyring** (`--disable-secret-service`): "Use a Mulberry keyring" or "Continue without keyring";<br>• **otherwise, the system keyring is looked at, without unlocking anything:**<br>&nbsp;&nbsp;– **not answering** (no session bus, KeePassXC not running, no database exposed): "No system keyring is answering. If you keep <app>'s passwords in one (KeePassXC…), start it and choose Retry." Buttons **Retry**, **Use a Mulberry keyring**, **Continue without keyring**. This replaces the Retry/Quit alert decided 2026-11-25: without a record, the application cannot know that the system keyring was chosen before;<br>&nbsp;&nbsp;– **this application's marker item found** (`application` = <app>, `type` = `store-marker`, no secret, written when the user chooses the system keyring), locked or not: the system keyring is used, no question; a locked keyring is unlocked by the provider's own prompt when a secret is first read (gnome-keyring finds locked items);<br>&nbsp;&nbsp;– **unlocked, no marker:** the question "Store passwords and tokens in: the system keyring (gnome-keyring, KWallet, KeePassXC…) / an <app> keyring protected by a passphrase", or continue without (Cancel: nothing is stored yet, decided 2026-11-25);<br>&nbsp;&nbsp;– **locked, the marker not visible** (a locked KeePassXC database shows nothing): the provider's unlock prompt at once (no question before it). Unlocked: looked at again. Cancelled, not answered in time, or still locked after it: "Use a Mulberry keyring" or "Continue without keyring" (the system keyring is not offered again);<br>• **no keyring in use** (the question was cancelled; **replaced 2026-11-30, see 2.6:** the "Keep Password in Keyring" box is disabled with a tooltip, nothing is asked during the session; the text below is kept for reference): each time a secret is to be saved (an account's "Save password" ticked, or an OAuth2 sign-in that returns a refresh token, task 3.4), the question is asked again. Cancel again: an alert "No keyring chosen: this password (or token) is kept only until <app> quits, and will be asked again next time", then the application continues with the secret in memory. The question also comes again at the next start;<br>• the choice is never stored in the preferences, nor in another file: the `.keyring` file, or the marker item, are the record;<br>• **both exist** (a move interrupted, or an old file left behind): the `.keyring` file wins; the system keyring is not contacted, so no warning is possible;<br>• **the keyring in use is always shown** (decided 2026-11-29) at the right end of the main window's status bar, right-aligned: `Keyring: system`, `Keyring: <app>`, `Keyring: <app> (locked)` (wrong passphrase), or `Keyring: none (this session only)` (texts decided 2026-11-29; <app> from the application identity);<br>• **changing later** (2.5e, deferred 2026-11-30 until the new GUI toolkit is in use): a command in the preferences moves all secrets to the other store, then deletes the old one (the `.keyring` file, or the items and the marker). Until then the store can be changed by hand: remove the `.keyring` file, or the marker item (`secret-service-tool remove store-marker:`), and the question comes at the next start (the secrets are not moved: passwords are asked again, and refresh tokens need a new sign-in);<br>• **done in steps** (proposed 2026-11-29): 2.5a the choice logic without GUI (`CSecretStoreChoice`: the sequence with its dialogs behind an interface, the passphrase policy; the marker item, `Exists()` without unlocking, the locked state and the unlock prompt in the system keyring store; tests); 2.5b the start-up dialogs, creating the <app> keyring and writing the marker, the status bar, removing the test switch `MULBERRY_SECRET_STORE` (done 2026-11-30: `CMulberryAppKeyring.cpp` runs the sequence; `CKeyringPassphraseDialog` asks the passphrase of the keyring file, OK and Quit, again after a wrong one, or a new passphrase typed twice with the policy checked as it is typed; Cancel there returns to the choice; a marker that cannot be written is reported and the system keyring used for the session; texts with the application's name from the identity; one line on standard error for the store chosen; `CPasswordManager::Description()` for the status bar of the main window); 2.5c the weak-passphrase alert and the passphrase change (done 2026-11-30: after a successful unlock with a passphrase missing the policy, an alert names the missing rules, buttons Change Passphrase and Continue; the change uses `CKeyringPassphraseDialog` in a third mode (typed twice, policy checked as typed) and `CKeyringStore::ChangePassphrase` (entries written again, new file then rename; on failure the old file and passphrase stay); test keyrings with a weak passphrase are made with `keyring-tool create`, which applies no policy); 2.5d "no keyring in use" (dropped 2026-11-30, replaced by the disabled box of 2.6); 2.5e moving between stores (deferred 2026-11-30 until the new GUI toolkit is in use: it is a preferences command with its own dialogs);<br>• **passphrase policy** for a new <app> keyring or a passphrase change: at least 8 characters, with at least one lowercase letter, one uppercase letter and one digit; other characters allowed. The message names the rule that is missing; the passphrase is typed twice;<br>• **existing keyring with a weak passphrase** (decided 2026-11-25): after a successful unlock, an alert "The keyring passphrase does not meet the current policy" with two buttons: **Continue** (the keyring is used as it is) and **Change Passphrase** (new passphrase satisfying the policy, typed twice; the file is re-encrypted, new file then rename). Never forced; the alert comes again at each start while the passphrase is weak | **live:**<br>• fresh home folder with gnome-keyring running: the question appears; system chosen: secrets stored, the marker visible in Seahorse; restart: no question;<br>• same with the <app> keyring: passphrase asked twice; restart: only the passphrase is asked;<br>• an existing `.keyring` (today's Mulberry): only the passphrase is asked, as before;<br>• new preferences file with an old `.keyring` (reinstall): no question, passphrase only;<br>• passphrase dialog, Quit: the application exits, nothing written;<br>• fresh home folder, Cancel at the question: the application starts; tick "Save password" on an account: the question again; Cancel: the alert, the password works until quitting and is not on disk; restart: the question at start;<br>• KeePassXC closed after choosing it: the "not answering" dialog; start KeePassXC, Retry: secrets found; Continue without keyring: the application starts, nothing written;<br>• KeePassXC database locked after choosing it: KeePassXC's unlock prompt at start, then the secrets found; Cancel at the prompt: "Use a Mulberry keyring" or "Continue without keyring";<br>• gnome-keyring locked after choosing it: no question at start, its prompt when the first password is read;<br>• no session bus: the "not answering" dialog;<br>• the status bar shows the keyring in use in each case above;<br>• policy: `password`, `abcdefgh`, `ABCD1234`, `Abc123` refused with the right message, `sDf5az3r` accepted;<br>• a `.keyring` made by today's Mulberry with the passphrase `abc`: after unlock the alert appears; Continue: secrets read; Change Passphrase: restart asks the new one, secrets intact;<br>• move from one store to the other and back: all secrets kept, the old store removed (with 2.5e, deferred) | M–L |

**Passwords out of the preferences file (required).** Today's state, from the
code:

- **The only place that writes passwords** to `preferences.mbp` is
  `CAuthenticatorUserPswd::GetInfo()` (`Sources_Common/Application/Preferences/CAuthenticator.cpp:310-313`).
  It does so when the account's "Save password" box is ticked, scrambled
  with the fixed key "Modified-UTF7".
- Every account type uses it: IMAP, POP3, SMTP, ManageSieve, LDAP, CalDAV,
  CardDAV, the remote-preferences account (WebDAV, IMSP, ACAP) and the
  password-based authentication plugins.
- When preferences are stored on a server, the scrambled passwords travel
  there too.
- **Places that only read:**
  - the current authenticator format (`CAuthenticator.cpp:338`);
  - three old formats: address accounts (`CAddressAccount.cpp:304`), the
    global `Password` key of 1.x files (`CPreferencesRW.cpp:818`) and the
    deprecated remote-preferences `Password` key (`CPreferencesRW.cpp:976`).
- **Not affected:** the S/MIME/PGP passphrase cache
  (`CSecurityPlugin.cpp:2713`) and the multi-user login password
  (`CAdminLock::mInitialPswd`) are kept in memory only.
- **The keyring path:** after each successful login `CINETProtocol::Logon()`
  adds the password to the keyring when one is active
  (`CINETProtocol.cpp:451`), whether or not the box is ticked.

| # | Task | Check | Size |
|---|---|---|---|
| 2.6 | **Never write passwords to the preferences:**<br>• `CAuthenticatorUserPswd::GetInfo()` always writes an empty password field, keeping the field so that older versions still read the file (they will ask for the password);<br>• the "Save password" box now means "remember the password in the chosen keyring": its label changes (one text change in each authentication panel); the administrator lock `mLockSavePswd` still forbids it;<br>• the keyring receives a password only when the box is ticked, and loses it when the box is unticked (today it receives every password used);<br>• no keyring in use (the question of 2.5 was cancelled): a ticked box asks the question of 2.5 again; Cancel gives the alert of 2.5 and keeps the password in memory for the session; Cancel keeps the password for the session. **Replaced 2026-11-30** (2.5d judged too complex): without a keyring in use (`--no-keyring`, or none chosen at start), the box is disabled, with a tooltip explaining why and how to choose a keyring (quit, start again, choose one); its saved state is kept unchanged in the preferences;<br>• **done 2026-11-30:** `GetInfo()` writes an empty password; `CPasswordManager::GetPassword`/`AddPassword`, used by every protocol (15 places), read and store only when the account keeps its password (`KeepsPassword`: the box ticked and not locked by the administrator), and `AddPassword` removes it otherwise; after the preferences dialog, `ForgetPasswords()` removes at once the passwords of the accounts whose box is unticked (mail, SMTP, remote preferences, ManageSIEVE, address books, calendars); the box reads **"Keep Password in Keyring"** (simple preferences panel and authentication panel). Passwords in older preference files are still read (migration 2.7); used before 2.7, they go to the keyring at the next logon when the box is ticked. Change for existing keyrings: they received every password used, and supplied it whatever the box; now an account with the box unticked asks its password, and its old keyring entry is removed | accounts of every type with "Save password" ticked, preferences saved: `grep` finds none of the passwords in `preferences.mbp`, nor in the copy stored on a remote preferences server; after a restart the passwords come from the keyring; with the box unticked, the password is asked again and is not in the keyring | M |
| 2.7 | **One-time migration of saved passwords** (revised 2026-11-30: the keyring is chosen at start by 2.5, and **no password may ever be lost**, since a user may have forgotten one). Every reader of the four formats counts the passwords it decodes (`CAuthenticatorUserPswd::CountReadPassword`); the preferences file object keeps the count (`CPreferencesFile::PasswordsHeld`). After the preferences are loaded (at start, or when another file is opened):<br>• **a keyring in use:** "<app> no longer keeps passwords in the preferences file, but N saved passwords are still in it, scrambled, not encrypted. This is a serious security problem, impacting your accounts. Move them to the system keyring (the <app> keyring) now?" **Move to Keyring:** the passwords of the accounts that keep them (2.6) are stored, then a local file is written again at once without them (a remote one at its next save: its saves write only what changed, so the six account lists are marked changed, fixed 2026-11-30; the local copy of remote preferences for disconnected use, `Disconnected/Preferences/<account>/Default.mbp`, keeps its old content until it is next written, when going offline); a password that cannot be stored leaves the file unchanged. **Not Now:** the explanation below;<br>• **no keyring in use:** "No keyring is in use in this session, so the passwords cannot be moved now." and the explanation, with **Continue** and **Quit** (Mulberry exits, nothing written);<br>• **while the file holds passwords, it is never written** (`SavePrefs` refuses, with one line on standard error: at quit, going offline, the write-back of an older version, the original local file of remote preferences); in the preferences dialog **OK, Save As and Save Default are disabled**, each with the explanation as tooltip (`CHintArea`). The explanation (decided 2026-11-30): "<app> no longer keeps passwords in the preferences file, but N saved passwords are still in it, scrambled, not encrypted. This is a serious security problem, impacting your accounts. / The passwords will be used for this session, but the preferences cannot be changed until the passwords are moved to a keyring: writing to the preferences file during this session will not be accepted. / You will be asked again about the migration at the next start. It is highly recommended to proceed with this migration as soon as possible.";<br>• **nothing changes in the keyring until the migration** (decided 2026-11-30, after a live test where the logins of a "Not Now" session stored passwords through 2.6): after Not Now, or Continue without a keyring, `CPasswordManager::HoldSecrets` makes every keyring write and removal of the session do nothing, typed passwords included; reading is unchanged;<br>• accounts whose password is not kept (box unticked, administrator lock): used for the session, not stored (2.6);<br>• **safe save** of local preferences (decided 2026-11-30; until then the file was truncated and rewritten in place): a new file next to the old one, flushed, given the old mode, renamed over it; a symbolic link is kept;<br>• the documentation advises changing passwords whose old preference files may have been copied (backups, exported files) | a preferences file from today's Mulberry with saved passwords for IMAP, SMTP, CalDAV and the remote account: after Yes, the file has no password and the accounts connect without asking; after No, the accounts ask, and the file has no password; an old 1.x file with the global `Password` key is migrated the same way | M |
| 2.8 | **No keyring: `--no-keyring`** (decided 2026-11-30; it replaces the safe mode `--safe-mode` of 2026-11-25, deferred, see below), for starting when a keyring cannot be used, for example a broken system keyring or a forgotten passphrase:<br>• neither the `.keyring` file nor the system keyring is opened, read or written (no D-Bus call); the choice of 2.5 and the migration of 2.7 are skipped;<br>• secrets are kept in memory for the session (`CPasswordManagerMemory`): passwords are asked when needed and kept until quitting; nothing else changes (connections, preferences, mail);<br>• a line on standard error at start; with 2.5b, the status bar shows `Keyring: none (this session only)`;<br>• given to an instance that is already running (the MDI server forwards options), it is ignored with an alert;<br>• in `mulberry -h`; the dialogs of 2.5 that send the user elsewhere (wrong passphrase, system keyring not answering) mention it;<br>• **deferred: the safe mode** (`--safe-mode`, a read-only session on the disconnected copies, without network, keyring or password). The analysis of 2026-11-29 found it larger than planned (L, three steps): the mailbox read-only flag does not protect writes (the allowed flags, closed target mailboxes, drafts autosave, the SMTP queue), and address books and calendars have no enforced read-only state. Choke points found: `CLocalClient::ValidateCache` (local copies not writable), the `CMbox` write operations, `CAdminLock::CanSend`, `CAdbkProtocol` and `CCalendarStoreNode`/`CCalendarProtocol` writes, `CPreferencesFile::SavePrefs`, `CConnectionManager::Connect` and `CTCPSocket::TCPStartConnection`, `CMailControl::PromptUser` | **live:**<br>• `mulberry --no-keyring`: no passphrase dialog, no KeePassXC prompt, the line on standard error; an account asks its password once, and not again in the same session;<br>• `.keyring` and the system keyring items unchanged after quitting (checksum of `.keyring`; `secret-service-tool keys`);<br>• a normal start afterwards: the keyring as before;<br>• `mulberry --no-keyring` while Mulberry runs: the alert in the running instance, its keyring unchanged | S |
| 2.9 | **Audit test** (moved after stage 3 on 2026-11-30, then after stage 6 on 2026-12-04, to be discussed again then: a full form, the runtime check below in debug builds, or a light form, an automatic test that every authenticator type, the OAuth2 one included, never writes its secret in `GetInfo()`; no leak path is known today): a debug-build check, run when the preferences are saved, that no value read from the secret store or typed in a password dialog during the session appears in the text written. A failure is logged as an error | the check fires when the `GetInfo()` change is reverted on purpose, and stays silent otherwise | S |

### Stage 3: the OAuth2 authenticator and sign-in (no protocol uses it yet)

**Delayed until tasks H0–H3 of `ASYNC-HARMONIZATION-PLAN.md` are done**
(decided 2026-11-29): building as C++20, bundling stdexec behind the `mx::`
header, the GUI-free main-thread scheduler with its JX adapter, the
`IoContext`/`Blocking` helpers, and the written rules. Stage 3 is the first
new code built on them. This changes three tasks; their table rows below are
read with these changes:

- **3.3, token manager:** "one refresh at a time" is a shared sender
  (`split()`) per (provider, user) instead of a mutex held during the HTTP
  request. Each connection thread waits with `sync_wait`, and only one
  request is made (pattern 6.4 of that plan). Cancellation is a stop token.
- **3.4, sign-in dialog:** not a `CTaskSync`. The sign-in runs as a sender
  on an I/O context (`Blocking` around the core's blocking call, which takes
  a `std::stop_token`), continues on the main scheduler to update the dialog,
  and is owned by the dialog's async scope. Cancel requests stop on that
  scope (pattern 6.3). A protocol thread that needs a sign-in waits for it
  with `sync_wait` (pattern 6.2).
- **6.1, device code:** the same shape as 3.4. The progress (code, URL,
  remaining time) is posted to the main scheduler, and polling stops through
  the stop token.
- **Core library:** the `const std::atomic<bool>* cancel` fields of
  `Libraries/OAuth2` (`Http.h`, `Listener.h`, device-code polling) become
  `std::stop_token` in task H3, before stage 3 uses them (**done
  2026-12-01:** `HttpSettings::stop`, `ListenerSettings::stop`). The rules for
  stage 3's code are in `CODING-NOTES.md`.

| # | Task | Check | Size |
|---|---|---|---|
| 3.1 | **Model:**<br>• `eOAuth2` in `CAuthenticator`, and `CAuthenticatorOAuth2` derived from `CAuthenticatorUserPswd` (existing casts stay safe);<br>• fields: user/e-mail, provider ID (or "automatic"), client ID, client secret, tenant;<br>• copy, assign, compare;<br>• `GetInfo`/`SetInfo` write only the non-secret fields (user, provider, client ID, tenant), with `CFutureItems` kept; the client secret stays in memory in the object: storing it in the keyring is part of 3.2c (moved 2026-12-02);<br>• `RequiresUserPswd()` false;<br>• **the clean refusal in every protocol** (decided 2026-12-02: in 3.1, not 3.2): IMAP, POP3, ManageSieve (`CINETClient`), SMTP, LDAP, CalDAV, CardDAV and WebDAV preferences show "OAuth2 is not supported for <protocol> yet", send nothing and never fall back to a password or to anonymous;<br>• until 3.2b, the preferences dialog keeps an OAuth2 account's method ("OAuth2" in the Method popup only for such an account, with the empty panel), so OK does not turn it into Anonymous;<br>• the protocol URLs of an OAuth2 account carry its user, like those of a password account | preferences round trip (save, restart, same values); old preference files unchanged; a file saved by the new version opened by the previous Mulberry (test binary from `master`): the account falls back without a crash (documented behaviour); an OAuth2 account (hand-edited preferences) gives the "not supported yet" error for each protocol | M |
| 3.2a | **The provider files at start** (split from 3.2 on 2026-12-03; section 7 decided it, no task did it in Mulberry): `Sources_Common/OAuth2/COAuth2Providers` (no GUI) and `CMulberryAppOAuth2.cpp` (the dialogs), called from `CMulberryApp::OpenUp()` before the keyring is chosen:<br>• the system file at `${sysconfdir}/<app>/` (the build gives Mulberry `MULBERRY_SYSCONFDIR`, as it gives the core library its own), or the file named by `MULBERRY_OAUTH2_SYSTEM_CONFIG`; the user file in `~/.config/<app>/`;<br>• permissions of both files, and of the keyring file `.keyring` unless `--no-keyring`: one dialog listing every finding, **Fix Permissions** (only when something is fixable) and **Continue**; after a fix what is left is shown once more; the findings also on standard error;<br>• an invalid file: the message with file, line and column in a dialog (button Quit) and on standard error, then Mulberry exits with status 1; a missing system file is not an error;<br>• the loaded configuration kept for 3.2b, 3.2c and 3.3 (`COAuth2Providers::Get()`) | `gmake -C Linux check` runs `oauth2-providers-test` (places, findings, fixes, loading, errors); **live:** a user file with mode 0644 → the dialog, Fix Permissions → mode 0600 and no dialog at the next start; `.keyring` with mode 0644 → listed too; a user file with an unknown key → the message with line and column, Mulberry exits with status 1; no user file and no system file → Mulberry starts as before | S–M |
| 3.2b | **Preferences GUI:**<br>• "OAuth2" in the Method popup (`CPrefsAccountAuth::BuildAuthPopup`) for IMAP, POP3, SMTP, Sieve, CalDAV and CardDAV accounts (and any account that already has it);<br>• **layout (decided 2026-12-03):** the preferences window is enlarged from 650×430 to 750×510 (the Accounts page 500×480, the Authentication tab 460×315, the method panels 430×200; the other pages keep their size; **fixed 2026-12-07:** they did not, `JXCardFile` fits every card to the card area, so the 400×400 pages and their elastic widgets were stretched to 500×480, overlapping; `CPreferencesDialog::AddPanel` now gives each page its own size back, fixed at the top left), and the panel `CPrefsAuthOAuth2` shows the user (e-mail), the provider popup (Automatic, then the providers of the files in their order, plus an unknown chosen ID kept) with the provider "Automatic" chose beside it, the client line and a **Client Settings…** button; the dialog `CPrefsOAuth2ClientDialog` holds the account's own client ID, client secret and tenant (active for a provider whose endpoints use `{tenant}`), shows what empty fields use, and checks the client ID's form as it is typed; its OK changes only the panel. Sign In Now (3.4) goes beside the button, Move Client Secret to Keyring… (3.6) in the dialog;<br>• **a read-only line showing where the client comes from** (decided 2026-11-28): "This account's own client", or "Client from <file>" naming the user or system provider file, and where its secret is: "secret in the keyring" (3.2c, 3.6), "secret entered for this account" (until 3.2c), "secret in that file" / "secret in <file>", or "no secret (public client)"; the files' secret counts only for the files' client ID, also in the core's `WithAccountSettings()` (fixed 2026-12-03: it gave an account's own client ID the files' secret of another client);<br>• the logic without GUI in `Sources_Common/OAuth2/COAuth2AccountClient` (resolution of Automatic: the server, then the user's domain; the popup's choices; the texts), reused by 3.2c; the core's `Provider` records which file set `client_id` and `client_secret` (`client_id_file`, `client_secret_file`) | `gmake -C Linux check` runs `oauth2-account-client-test`; `oauth2-unit` checks the new fields; **live:** the item appears for those account types and not for LDAP, WebDAV preferences or IMSP/ACAP; values saved; the "comes from" line is right for an account with its own client, for one using the user file's client (secret in the file, then in the keyring after 3.6), and for Microsoft (no secret); connecting with OAuth2 still gives the clean "not supported yet" error (3.1) | M |
| 3.2c | **The account's own client secret in the keyring** (moved from 3.1 on 2026-12-02):<br>&nbsp;&nbsp;– written when the preferences dialog's OK applies the changes (where 2.6 forgets unticked passwords), never while the preferences file is saved, and not when the dialog is cancelled;<br>&nbsp;&nbsp;– decided from the applied preferences, never from a "changed" comparison: `CAuthenticatorOAuth2::operator==` ignores the secret, so a change of the secret alone must still be stored (checked 2026-12-03: OK replaces the whole preferences object, so the secret typed in 3.2b reaches the accounts);<br>&nbsp;&nbsp;– under `oauth2-client-secret:<provider>:<client ID>`, one entry shared by every account using that client (decided 2026-11-28);<br>&nbsp;&nbsp;– "Automatic" is resolved from the provider files (the account's server name, then the user's e-mail domain) with the configuration loaded by 3.2a; a typed secret whose provider cannot be resolved is refused with a message, not stored under a wrong key;<br>&nbsp;&nbsp;– the entry is removed when the accounts used that client before the dialog and no longer use it after OK, and no provider file's client is that client (**done 2026-12-03 this way instead of a key listing**: an entry this preferences file never used, for example one of another preferences file sharing the keyring, is never removed; none is removed when another preferences file was loaded in the dialog);<br>&nbsp;&nbsp;– a stored secret is then forgotten by the account (the panel finds it in the keyring: "secret in the keyring", or "kept for this session only" with the memory store); a refused or unstored secret stays in the account's memory, the refusals shown in one dialog;<br>&nbsp;&nbsp;– the decision (what to store, refuse and remove, from the keys in use before, the accounts after and the provider files) is a pure function, `Sources_Common/OAuth2/COAuth2ClientSecrets`, tested without GUI or keyring (`oauth2-client-secrets-test`); `CMulberryApp::ApplyOAuth2ClientSecrets` carries it out | an own secret typed then OK: one `oauth2-client-secret:…` entry (`keyring-tool keys`), none after Cancel; two accounts on one client share it; the entry is gone when the last account using it switches to another method | M |
| 3.3 | **Token manager** (`Sources_Common/OAuth2/COAuth2Manager`), the glue between accounts and the core:<br>• one entry per (provider, user), shared by every account and connection of that user. The same Google user's IMAP, SMTP, CalDAV and CardDAV use one refresh token, which matters for Google's 100-tokens-per-user limit;<br>• a mutex, so one refresh runs at a time;<br>• access token in memory with its expiry, refreshed 2 min before it;<br>• refresh token read from and written to the secret store (2.3), replaced on rotation;<br>• `GetAccessToken(account, scopes, interactive)`;<br>• **done 2026-12-03:** `COAuth2Manager` (no GUI, no keyring: the keyring, the token endpoint, the sign-in of 3.4 and the clock are functions given by the application) and `COAuth2Tokens` (the application's manager with `CPasswordManager`, stopped at quit after `async::Shutdown()`; `MakeRequest(account)`); the account's client in `COAuth2AccountClient::MakeRequest` (the provider resolved, the account's client ID and tenant applied, the secret typed and not yet stored, else the keyring's, else the files' for their own client; the scopes of the service: mail, calendar, contacts). Pattern 6.4 with a `std::condition_variable_any` instead of a `std::shared_future`: a caller's stop token ends its own wait (a future cannot be waited for with one), the refresh goes on for the others. Each (provider, user) has its own I/O thread, created with its first request, so a slow provider or a sign-in does not hold up the others. Access tokens are kept per scope list (a Microsoft token is for one service), the refresh token once per (provider, user). invalid_grant removes the refresh token from the keyring; a refused client keeps it; failures are not kept (the next call asks again). Asked on the main thread: refused at once (rule R5). **The store's lock** (decided 2026-12-03): the keyring file and the memory store had no lock, while protocol threads (mail check, SMTP sending) already read passwords besides the main thread, and the token manager adds its threads; `CPasswordManager` now holds one `std::mutex` around their calls (`LockStore()`: `GetSecret`, `SetSecret`, `RemoveSecret`, and the keyring file's unlock, passphrase change and state). Not for the system keyring, which serialises its calls itself while keeping the user interface alive: a lock there would freeze the user interface behind another thread's keyring prompt, and make a call made from its pump a deadlock instead of today's "busy" refusal. Not called yet: the protocols use it in stage 4, the sign-in comes with 3.4 (until then: "<user> is not signed in to <provider>.") | `gmake -C Linux check` runs `oauth2-manager-test` (fake keyring and token endpoint; replaces the debug menu or switch): 8 threads asking at once cause one refresh and get the same token; expiry with the 2-minute margin; rotation written to the keyring; other scopes; invalid_grant, invalid_client, other errors; the sign-in; a caller's stop; the manager destroyed during a refresh | M |
| 3.4 | **Sign-in dialog** (a `CTaskSync` like `CUserPswdTask`, run on the UI thread):<br>• "Signing in to <provider> as <user> in your browser…";<br>• buttons Copy URL, Open Browser Again, Cancel;<br>• the browser opened through the existing URL launcher (`CURLHelpersMap::LaunchURL`), checked for shell quoting of `&` in URLs, or `posix_spawnp` directly;<br>• **"Sign In Now" button in the panel** runs the flow without connecting to any server;<br>• no keyring in use: before the refresh token is stored, the question of 2.5; Cancel again gives its alert and keeps the token in memory for the session (**replaced** by 2.6's decision of 2026-11-30: without a keyring the token is kept in the session's memory store, nothing is asked);<br>• **done 2026-12-03:** the steps without GUI in `Sources_Common/OAuth2/COAuth2SignIn` (the client ID's form offline, the loopback listener, `ProbeClient` before the browser, PKCE, state and `login_hint`, the browser, the wait of 5 minutes, the code exchange; errors as `TokenError`s with one readable line, so the token manager words them); the browser through the core's `OpenBrowser` (`posix_spawnp`, no shell, the URL checked; not `CURLHelpersMap::LaunchURL`); the dialog `COAuth2SignInDialog` (modal; the sign-in on its own I/O thread in the application's scope, progress and end posted to the main thread; Cancel, Escape and the close box request a stop and the dialog closes when the sign-in has ended; Open Browser Again on a separate thread, as a launch waits a few seconds for a failure; Copy URL to both X selections); the token manager's sign-in is a handler the GUI layer installs at start (`CMulberryApp::InstallOAuth2SignIn`: the manager's thread waits with `sync_wait` for the dialog on the main thread, pattern 6.2); **Sign In Now** in the panel uses the settings shown (not yet saved) and asks the token manager on an I/O thread (`COAuth2Tokens::GetAccessTokenAsync`): a stored refresh token gives a token without the browser; the answer is an alert ("Signed in to <provider> as <user>.", or the error; nothing after Cancel) | `gmake -C Linux check` runs `oauth2-sign-in-test` (the real listener, a fake browser, client check and exchange: the steps, the URL's parameters and PKCE, the provider's refusal, a refused client without browser, a client ID of the wrong form, the time limit, a forged state, a cancellation); **live:** G, MP, MW sign in from the preferences; restart Mulberry, "Sign In Now" again: no browser (refresh from the keyring); Cancel and timeout leave the account unchanged; a wrong client ID shows the provider's error | M–L |
| 3.5 | **Account check after sign-in:** the e-mail address in the ID token (or Microsoft's `preferred_username`) is compared with the account's user. A different account chosen in the browser is reported ("You signed in as …; this account is …"), not silently used;<br>• **decided and done 2026-12-03:** the check `COAuth2SignIn::CheckAccount` (no GUI; case ignored; Microsoft's `preferred_username` when there is no `email`), made by the sign-in dialog when the tokens arrive. Another account: "You signed in to <provider> as <address>; this account is <user>." with **Sign In Again** (Return; the same dialog starts again with the provider's account chooser: `prompt` = `select_account` plus the provider's own values, Google `select_account consent`, Microsoft `select_account`), **Cancel** (Escape; the tokens are dropped, nothing stored) and **Use Anyway** (the tokens kept for the account's user: aliases, a UPN that is not the address). No ID token, an unreadable one, or one without address (Yandex, Mail.ru and Zoho ask for no `openid`): the sign-in is used, one line on standard error says the account was not checked; an ID token issued to another client is also noted there. Only at sign-in: a refresh does not check again. Cancel pressed while the tokens arrive: cancelled, the tokens dropped | `oauth2-sign-in-test` checks the comparison and the prompt; **live:** G signs in while another Google account is selected in the browser: warning shown | S |
| 3.6 | **Moving a client secret from the user provider file to the keyring** (decided 2026-11-28), a manual operation asked for by the user at account level:<br>• in the OAuth2 Client Settings dialog (3.2b), "Move Client Secret to Keyring…", enabled only when the account's client comes from the **user** provider file and that file holds its secret, and a real keyring is in use (system or Mulberry keyring; refused with the memory store of 2.3, which would lose the secret at quit);<br>• a confirmation: the secret belongs to the client, not to the account, so the dialog names the client ID and the number of accounts using it ("used by N accounts: they will all read it from the keyring");<br>• the secret is stored under `oauth2-client-secret:<provider>:<client ID>` and read back; only then is the file changed: the value of that provider's `client_secret` becomes `""`, the rest of the hand-written text kept as it is (positions from the strict parser's index, task 1.3), after a copy `oauth2-providers.conf.json.bak-<date>`, written atomically with mode 0600;<br>• the system provider file is never changed (it holds no user secrets, rule of section 7);<br>• from then on the client secret for (provider, client ID) is looked up in the keyring first, then in the provider files (section 7);<br>• **done 2026-12-03:** the text edit in the core (`oauth2::ClearClientSecret`: the text checked as `Load()` does, the value found by the strict parser's index, the result parsed again and compared with the expected document); the move without GUI in `Sources_Common/OAuth2/COAuth2SecretMove` (`CanMove`, `Move`); `COAuth2Providers` keeps the user file's text as read at start, so a file changed since is not overwritten ("Restart the application to use the file as it is now"). **Slightly wider than written above:** the button is enabled when the account uses the provider files' client and the **user** file holds its secret, also when the client ID itself comes from the system file (a site installation whose users add the secret); disabled, with the reason as hint, for an own client, a secret in the system file, no secret, a secret already in the keyring, no keyring in use, or the keyring held until the passwords of 2.7 are moved. The confirmation counts the accounts of the preferences being edited that use the client; the move is done at once, not at OK (Cancel does not undo it). The copy is `<file>.bak-YYYYMMDD-HHMMSS` beside the real file (a symbolic link is followed and kept), mode 0600; the success message says it still holds the secret, to be deleted once the accounts work. The secret stored but the file not written (the copy or the write failed): the message asks to remove the value by hand; the keyring comes first anyway | a user file with the Google client and its secret, two Google accounts on "Automatic": after the move, the file's `client_secret` is `""`, the rest of the file byte for byte identical, the backup copy holds the old file, `keyring-tool keys` shows one `oauth2-client-secret:google:…` entry; both accounts refresh their tokens; with the memory store the command is refused; a file that changed on disk since it was read is not overwritten (the move is refused with a message) | S–M |

### Stage 4: mail protocols

| # | Task | Check | Size |
|---|---|---|---|
| 4.1 | **IMAP, XOAUTH2:**<br>• capability flags `AUTH=XOAUTH2`, `AUTH=OAUTHBEARER` in `CIMAPClient` (today only PLAIN, LOGIN, ANONYMOUS and SASL-IR are recorded);<br>• `DoOAuth2Authentication` in `CINETClient`, modelled on `DoExternalAuthentication`;<br>• initial response when `SASL-IR` is advertised, else continuation;<br>• **error challenge:** a `+ <base64 JSON>` after the payload is answered with an empty line and treated as a failure. Today `INETProcess` treats any `+` as progress;<br>• `CMailControl::PromptUser`: for OAuth2, get the token before SASL; on failure refresh once, retry, then sign in interactively, then give up;<br>• **Microsoft's "NO User is authenticated but not connected."** (decided 2026-11-27, seen in task 1.8: the token is accepted, but the front end reached cannot attach the mailbox; about 6 connections in 10 for MP): close the connection and retry on a new one, with the same token: up to 5 tries with a short pause between them, then a longer pause, then up to 5 more tries, then give up (pause lengths chosen in this task); not a token failure (no refresh, no sign-in); the user sees an error only after the last try;<br>• **split 2026-12-04:** 4.1a everything but the retries on new connections; 4.1b those retries and the debug switch breaking the token;<br>• **4.1a done 2026-12-04:** `AUTH=XOAUTH2`/`AUTH=OAUTHBEARER` recorded (`CIMAPClient`; `OAuth2Supported()` true for IMAP only, the other protocols keep the clean refusal of 3.1 until their task); `CINETClient::DoOAuth2Authentication`: the request of the account (`COAuth2Tokens::MakeRequest`), XOAUTH2 with SASL-IR or after the empty continuation; the text of a `+` line is now kept, so a continuation after the token is read as the error challenge (`oauth2::ParseSaslErrorChallenge`) and answered with an empty line; attempts: the token in memory or refreshed, then after a refusal (the token forgotten: `InvalidateAccessToken`) a refreshed one, then, only when the challenge blames the token (401, `invalid_token`) or there is none, a new sign-in (`COAuth2Manager::SignIn`, added: one sign-in made in the last minute counts, so connections refused together ask once), then the server's answer is shown; a cancelled sign-in shows nothing. The token comes from `COAuth2Tokens::TokenForLogon` on any thread: on a protocol thread it blocks; on the main thread the refresh waits with the busy machinery (Escape cancels) and a sign-in waits running the main loop for its dialog, the busy cursor paused (JX's busy event loop runs no tasks, so posted work would never run there); the sign-in dialog runs the main loop itself on each turn of its modal loop. The log never gets the token: "<redacted N bytes>" (with "Show Authentication Details"; nothing without, as before). Microsoft's "authenticated but not connected" is recognised: no refresh, no sign-in, the message says to try again (retried by 4.1b);<br>• **4.1b done 2026-12-04:** `CINETClient::Logon()` makes the logon (`LogonOnce()`: connection, TLS, capabilities, authentication) up to 10 times when the server answers "authenticated but not connected": 2 seconds between tries, 30 seconds after the fifth, the same token (no refresh, no sign-in); each wait is logged ("new connection in 2 s (try 3 of 10)") and keeps the user interface alive (busy dialog with Cancel after a few seconds; Cancel ends the logon without a message); the failures before the last are not shown, the last one is ("…could not open the mailbox, 10 times…"). Any other failure ends the logon at once, as before. Debug switch: `MULBERRY_OAUTH2_BREAK_TOKEN=1` in the environment spoils one token, the first sent in the run (a line in the protocol log says so), so the server refuses it and the refresh path runs. **Changed after the first live test (2026-12-04):** with the switch spoiling every logon's first token, Microsoft answered "not connected" 10 times: after a refused `AUTHENTICATE`, it does not attach the mailbox for a second one on the same connection. So the token is now obtained in `Logon()` **before** the connection is opened (also good for a sign-in in the browser, which may take minutes an open connection would not survive), each connection makes one `AUTHENTICATE`, and a refused token makes `Logon()` forget it and connect again with a refreshed one, then with one from a new sign-in (when the server blames the token), at once; only the last failure is shown. **Changed again after a live log (2026-12-04):** "not connected" sticks to the access token, not to the connection: 10 connections with the same token failed, each reaching another Microsoft server (the greeting names it), while a restart (a refreshed token) worked at once. So each "not connected" now forgets the token (in the manager too) and the next connection uses a refreshed one (never a sign-in), with the same pauses and at most 10 connections; this replaces "same token" decided with task 1.8. **Corrected the same day with better evidence:** a log line per connection (`OAuth2: token <8 hex of its SHA-256> (from memory | refreshed | new sign-in)`) showed 10 different tokens all failing, so the token is not the cause. The greeting names Microsoft's machine (UTF-16 base64): within one run every connection reached the same group (`MR1P264CA0147`–`0158`; earlier `CA0067`–`0096`), the working restarts other machines (`CA0024`, `CA0030`, `CA0044`, `CA0052`). The name resolves to 4 IPv4 addresses (two networks) and Mulberry used the first one for the whole run. So a "not connected" now also marks that address as avoided for the rest of the run (`CTCPSocket::TCPAvoidRemoteAddress`, shared by every connection; a lookup takes the first address not avoided, and starts again when all are), and the next connection looks the name up again; the log names the address. The new token per try is kept (harmless) | **live:** G, MP, MW: log in, list folders, open INBOX, read a message; with a deliberately broken token (debug switch) the failure path refreshes and succeeds; MP: the retries recover from "not connected" (IMAP log); IMAP log with "Show Authentication Details" contains no token | M–L |
| 4.2 | **IMAP, OAUTHBEARER:**<br>• used when the server advertises it (Gmail does; Microsoft does not);<br>• its failure answer is `%x01`;<br>• an advanced/debug setting forces XOAUTH2 for comparison;<br>• **done 2026-12-04:** the mechanism is the first of the provider's `sasl` list (provider files: Google and Yahoo `OAUTHBEARER` then `XOAUTH2`, the others `XOAUTH2`) that the server advertises (`AUTH=OAUTHBEARER`, `AUTH=XOAUTH2`); none: the logon fails, naming what was looked for. OAUTHBEARER is sent without host and port (optional with bearer tokens, RFC 7628), its error challenge answered with ^A (`AQ==`). The setting is a debug switch in the environment, like the others of stage 4: `MULBERRY_OAUTH2_SASL=XOAUTH2` (or `OAUTHBEARER`) replaces the provider's list | **live:** G with both mechanisms; MP and MW pick XOAUTH2 | S |
| 4.3 | **IMAP over time:**<br>• token expiry during a long session, with IDLE and reconnects (`INETRecoverReconnect` → `MboxServerReconnect` must ask the manager, not reuse the old token);<br>• several cloned connections at once (one refresh);<br>• a revoked grant (Google account → Security → third-party access; Microsoft → My Apps / account privacy) leads to the interactive sign-in;<br>• debug switch `MULBERRY_OAUTH2_LIFETIME=60` shortens the believed token lifetime;<br>• **done 2026-12-04:** nothing to change in the reconnect paths: every one (the protocol's logon, `Forceon`, the client re-created after an error, the clones, `MboxServerReconnect`) goes through `CINETClient::Logon()`, which since 4.1b asks the token manager before each connection (the token in memory while valid, else refreshed: one refresh for connections asking together; a revoked grant gives `invalid_grant`, the refresh token is removed and the sign-in is asked, from a background check too). The switch: `COAuth2Manager::Backend::lifetime` (a token is believed to expire that many seconds after it is received, when sooner than the provider says; the refresh margin is then at most a quarter of it: 15 s for 60 s), read by `COAuth2Tokens` from `MULBERRY_OAUTH2_LIFETIME`, with a line on standard error at start and at each refresh while it is set; `oauth2-manager-test` checks it;<br>• **live check postponed (decided 2026-12-04):** made on a real working day, Mulberry open 10+ hours with G and MW (IDLE, the real token expiry of about an hour, the servers' own behaviour when a token expires), without the lifetime switch; committed before it. **First run (2026-12-05):** MP passed (new mail arriving in the open mailbox after several hours); G could not be judged: every check failed on a message structure Gmail describes outside RFC 3501 (an attached message without envelope, body and line count, followed by extension data), fixed in `CIMAPClient::IMAPParseBody` on 2026-12-06 (not an OAuth2 problem). To repeat for G (and MW). Without the switch nothing is printed on standard output: refreshes appear in the protocol log (`OAuth2: token … (refreshed)`), only when a new connection opens after expiry; an open IDLE session needs none | **live:** G and MW kept open for 2 h with IDLE; 10 mailboxes opened in parallel; revoke and recover on G and MP; a second Google project, External in Testing mode (`docs/oauth2/register-google.md`), its client ID and secret in the test account's own fields (3.1, 3.2) rather than in the provider file, gives a natural `invalid_grant` test after 7 days | M |
| 4.4 | **SMTP:**<br>• the mechanism is chosen from the advertised list (`mAUTHTypes`) instead of the fixed check;<br>• the payload is written straight to the stream: the 1,024-byte `mLineData` buffer is too small for a Google token;<br>• Google's `334 <base64 JSON>` challenge answered with an empty line;<br>• on Microsoft's `535 5.7.3` and `5.7.139` (SMTP AUTH disabled): one refresh and retry, then a specific message;<br>• **done 2026-12-04**, as IMAP after 4.1b: `CSMTPSender::SMTPBegin()` obtains the token before connecting, then `SMTPBeginOnce()` (connection, EHLO, STARTTLS, AUTH); a refused token is forgotten and the sending connects again (QUIT first) with a refreshed token, then, when the server blames the token (Google's challenge 401, or no challenge), with one from a new sign-in; only the last failure is shown. `SMTPAuthenticateOAuth2()`: never without TLS; the mechanism chosen like IMAP's (`COAuth2Tokens::ChooseMechanism`, now shared, with `MULBERRY_OAUTH2_SASL`); `AUTH <mechanism> <initial response>` written straight to the connection, the log getting "<redacted N bytes>"; a `334` after it is the error challenge, answered (XOAUTH2 an empty line, OAUTHBEARER `AQ==`); Microsoft's `5.7.139` / "SmtpClientAuthentication is disabled" (also caught as `5.7.3` with that text): one retry with a refreshed token, then the explanation (authenticated SMTP disabled by the administrator, where to enable it) with the server's answer | **live:** send a message through G, MP, MW; MW with SMTP AUTH disabled (if the admin can show it): the message says that authenticated SMTP is disabled for the mailbox | M |
| 4.5 | **POP3:** parse the `SASL` line of `CAPA` (today unparsed); `AUTH XOAUTH2` with the payload as a continuation (RFC 5034 limits an initial response to 255 bytes); if Microsoft's POP servers show the "authenticated but not connected" failure of task 4.1, the same retry on a new connection;<br>• **done 2026-12-04:** `CPOP3Client` reads the `SASL` line of `CAPA` (`XOAUTH2`, `OAUTHBEARER`), never sends an initial response (the token follows the server's `+`), parses `+ ...` lines as continuations (until now any line but `+OK`/`-ERR` was an error, so the error challenge could not be read), and says it supports OAuth2; the rest is IMAP's (`CINETClient::Logon()` and `DoOAuth2Authentication()`: token before connecting, mechanism choice, error challenge, retries with a new token, "not connected") | **live:** G (POP enabled in Gmail), MP and MW (POP enabled); download one message | S–M |
| 4.6 | **ManageSieve:** `AUTHENTICATE "XOAUTH2"`/`"OAUTHBEARER"` with the string literal form in `CSIEVEClient`;<br>• **done 2026-12-05, untested on a real server** (no test account offers ManageSieve with OAuth2; committed so): `CSIEVEClient` reads `XOAUTH2`/`OAUTHBEARER` from the `"SASL"` capability and says it supports OAuth2; SASL data are strings there (`SaslDataAsStrings()`): the initial response is a non-synchronizing literal `{N+}` (a token is longer than the client's 1,024-byte quoted strings), the reply to an error challenge a quoted string (`""`, `"AQ=="`); a string line during AUTHENTICATE is read as the server's challenge (until now it was left unclassified and the client waited for another line). The rest is IMAP's (`CINETClient::Logon()`). Instead of unit tests (`CINETClient` cannot be built without most of Mulberry): `Sources_Common/Mail/INET_Clients/SIEVE/Tests/mock-managesieve.py`, a mock server on 127.0.0.1 checking the exchange Mulberry sends (forms of both mechanisms, the literal, the answer to the error challenge with `--challenge`), printing the user and the token's length only. **Also 2026-12-05:** IMAP, POP3 and ManageSieve no longer send a token over a connection without TLS (as SMTP since 4.4), but to a server on this machine (the connection's address 127.x.x.x: the mock, local test servers); the message says to choose SSL or TLS. The general preference for every credential is noted for the GUI toolkit migration (GUI-TOOLKIT-ANALYSIS.md, section 10) | with the mock: a ManageSieve account on `localhost:4190` without TLS, method OAuth2, user a Google address: the scripts list shows "mock"; the mock prints `AUTHENTICATE OAUTHBEARER (with an initial response)`, the user, "accepted"; with `--challenge`: the challenge answered `"AQ=="` ("right"), then a new connection accepted | S |

**End of stage 4:** Gmail, Outlook.com and Microsoft 365 mail work with OAuth2
in Mulberry.

### Stage 5: Google calendar and contacts

| # | Task | Check | Size |
|---|---|---|---|
| 5.1 | **Bearer for HTTP:**<br>• `CHTTPAuthorizationBearer` beside Basic and Digest;<br>• an `eOAuth2` case in the three `GetAuthorization()` functions (CalDAV, CardDAV, WebDAV prefs);<br>• on 401 refresh once and retry;<br>• **done 2026-12-07:** `CHTTPAuthorizationBearer` (`Authorization: Bearer`, the token wiped when freed; the log shows `<redacted N bytes>` as for Basic). `COAuth2HTTPAuthorizer`, owned by each of the three clients, answers their `GetAuthorization()` for an OAuth2 account before the user prompt: the first 401 gets the token in memory or a refreshed one (`COAuth2Tokens::TokenForLogon`, as the mail logon); a 401 to the token sent forgets it (here and in the manager) and refreshes; a token just refreshed and refused again, the server blaming the token (`error="invalid_token"` or no error in its `WWW-Authenticate: Bearer` challenge), gives a new sign-in; a token from a sign-in refused, or another error, shows the failure with the server's `error_description`; a token that worked for a while (more than 2 minutes) and then gets a 401 has expired: a refresh without any message. The 401 loops (`CWebDAVSession::Initialise` and the three `DoSession`) no longer show the HTTP error for a refused Bearer token. Never sent without SSL (but to 127.0.0.1/localhost). The log gets `OAuth2: token <fingerprint> (from memory / refreshed / new sign-in)` and the refusals. The debug switch `MULBERRY_OAUTH2_BREAK_TOKEN` moved to `COAuth2Tokens::SpoilThisToken()`, shared by mail and DAV (the first token of the run, whichever protocol sends it). The challenge parser and the step choice (`oauth2bearer`, `COAuth2BearerChallenge.cpp`) are tested by `oauth2-bearer-test` (`gmake check`). **Live check after 5.3:** the refresh asks for the account's scopes, and a Google grant made for mail does not include the calendar (`invalid_scope`); one consent for all scopes is task 5.3 | **live:** G CalDAV at `https://apidata.googleusercontent.com/caldav/v2/`: list calendars, read events, create, change and delete a test event | M |
| 5.2 | **CardDAV for Google** (discovery at `https://www.googleapis.com/.well-known/carddav`);<br>• **done 2026-12-08:** a CardDAV account without a path first asks the server's own address, `/.well-known/carddav` (RFC 6764), quietly; when the server has none (an error, or an answer without DAV), `/` as before. The first request of a session (`CWebDAVSession::Initialise`, shared with CalDAV and WebDAV preferences) now follows a redirect to the same server (at most 5; the address reached is `GetInitialisedURI()`, from which the principal is looked up), sends its fallback `PROPFIND` with `Depth: 0` and a `resourcetype` body instead of an empty one (infinite depth, refused by many servers), and takes a `207 Multi-Status` as WebDAV even without a `DAV` header. Seen anonymously (2026-12-08): Google answers `OPTIONS` with 400 and asks for authorization with `WWW-Authenticate: basic realm="Google APIs"` (not Bearer), at the well-known address and at the principal; what follows (the redirect, the `DAV` header, the properties) is only visible signed in: to be read in the protocol log of the live check. **First live check (2026-12-08):** the 5.3 sign-in worked, then Google refused the well-known address with `403` "Google Contacts CardDAV API has not been used in project … or it is disabled" (the API was not enabled in the project; `register-google.md` said "if listed"), and Mulberry hid it: it fell back to `/` and showed that address's `404`. Fixed: the fallback to `/` happens only when the server has nothing at the well-known address (404, 405, 410, 501, or a redirect to another server: `CWebDAVSession::InitialiseFoundNoAddress()`); any other failure is shown and ends the opening; and the error shown for a CalDAV, CardDAV or WebDAV-preferences request adds the explanation of a JSON error body (`{"error": {"message": …}}`, Google's CardDAV and Microsoft; and Google's GData XML `<internalReason>`, Google's CalDAV, seen in the same test when the CalDAV API was not enabled either: `403`, `accessNotConfigured`, content type `application/vnd.google.gdata.error+xml`. `CHTTPRequestResponse::GetErrorMessage()`, `CHTTPErrorBody::ErrorBodyMessage()`, test `http-error-body-test`, 41 checks); `register-google.md` names the Google Contacts CardDAV API as required. **CalDAV, same test:** with the path `/caldav/v2/<address>/user` (Google's principal), no calendar was listed: Google answers no `current-user-principal` (404 propstat), and Mulberry then listed the configured address, a principal that holds only proxy collections; it asked `calendar-home-set` only for an account without a path. Fixed (`CCalDAVCalendarClient::Initialise`): without `current-user-principal`, `calendar-home-set` is asked on the configured address (only a principal has it: Google's home `/caldav/v2/<address>/`, per Thunderbird and DAVx5, which ask it the same way), and the home is listed instead of a configured path that is the principal (also when the principal was found through `current-user-principal`); the home's href is decoded before `_Reset()` encodes it (CardDAV's too). Creating a calendar sent `MKCALENDAR /caldav/v2/<address with %2540>/…`: the root of the list was named with the encoded path while the calendars under it have decoded names, so a new calendar's name was encoded twice: fixed in `_Reset()` of `CWebDAVCalendarClient` and `CWebDAVVCardClient` (any server with "@" or a space in its path). Retested: the home lists the main calendar (`/caldav/v2/<address>/events/`), the ticked secondary ones (outside the home, `/caldav/v2/<id>%40virtual/events/`), the inbox, the outbox and the user's principal (`…/user`); all read. The principal was shown as an empty folder: entries whose resource type contains `DAV:principal` are now left out of the list (`CCalDAVCalendarClient::ListCalendars`), as the outbox already was. **Live result 2026-12-08:** CardDAV lists and reads the contacts; CalDAV lists and reads the calendars, and an event changed in Mulberry is saved (`PUT`, `204`); the user accepts the stage, further checks during normal use (not yet seen in a log: creating and deleting an event, editing a contact, a sign-in with the calendar unticked, `MULBERRY_OAUTH2_BREAK_TOKEN`, creating a calendar on SOGo after the encoding fix). Google does not support MKCALENDAR (its CalDAV guide): its refusal is shown; `register-google.md` says to create calendars on the web and tick them at calendar.google.com/calendar/syncselect. The principal and address-book home were already found with `current-user-principal` and `addressbook-home-set`. **Live check after 5.3** (as 5.1: a grant made for mail does not include contacts), or now with a Google address used only for contacts | **live:** G address book: read, create, change, delete a test contact | S–M |
| 5.3 | **Scopes:**<br>• the Google provider asks for mail, calendar and contacts in one consent, so that one refresh token serves every account of the user;<br>• the granted `scope` list is checked: if the user unticked calendar or contacts, the DAV account reports "access to Google Calendar was not granted" and offers a new sign-in;<br>• Microsoft accounts ask only for mail scopes (Graph is a later plan);<br>• **done 2026-12-08:** the token request (`COAuth2Manager::Request`) gets `sign_in_scopes` (every scope group of the provider: Google mail, calendar and contacts; Microsoft and Yahoo mail only, all they define), `required_scopes` (the account's service's own scopes) and `service`; a sign-in (`COAuth2SignIn`, the client check too) asks for `sign_in_scopes`, a refresh for the account's scopes as before (a subset of the grant). The manager checks the grant: a refresh refused with `invalid_scope`, or answered with a scope list without the service (RFC 6749 5.1), is "not granted" (`eScopeNotGranted`): quiet (a background check), the failure "Access to the calendar of <user> was not granted at the sign-in to Google."; interactive, a sign-in is offered with that reason, which the sign-in handler asks first (Sign In / Cancel; Cancel ends without another message), the new sign-in asking for every service; a sign-in that still leaves the service out keeps its refresh token (for the other services) but not the access token, and fails with the message telling to allow it at the next sign-in (Sign In Now), never offering another. A grant made before this task (mail only) is so replaced at the first CalDAV or CardDAV use. `TokenForLogon` on the main thread treats "not granted" like "sign-in required" (asked interactively after the quiet try). Tests: `oauth2-manager-test` (90 checks: invalid_scope, a list without the service, the offer, the reason, every service asked, unticked again), `oauth2-account-client-test` (86: the new fields for Google mail and contacts, Microsoft). **Live check of stage 5** (5.1, 5.2, 5.3 together): the Google project needs the CalDAV and CardDAV APIs and the scopes (`docs/oauth2/register-google.md`, steps C and D) | **live:** G sign-in with calendar unticked: mail works, calendar shows the message; sign in again with everything ticked: both work | S–M |

**After stage 5** (noted 2026-12-01): two HTML viewer tasks wait for the end of
this stage, LITEHTML-VIEWER-PLAN.md section 11.14: the incorrectly rendered
newsletter `42-free-tv-newsletter.html`, and the update of litehtml (upstream
commits that conflict with our patches).

### Stage 6: fallbacks and error messages

| # | Task | Check | Size |
|---|---|---|---|
| 6.1 | **Device code in Mulberry:** in the sign-in dialog, "Sign in on another device" for providers that support it (Microsoft; Yandex and Zoho in the table): code and URL shown, Copy, polling in the background;<br>• **done 2026-12-10, not yet tried live:** `COAuth2SignIn::RunDevice` (no GUI): the client ID's form offline, the code asked for (which checks the client; Microsoft's unknown client said as the client's problem), the code, its address and expiry given as progress, the token endpoint polled until the sign-in, the refusal ("the sign-in was refused on the other device"), the expiry or a stop; Microsoft's AADSTS7000218 says to turn on "Allow public client flows"; the request and the polling are replaceable for tests. The dialog `COAuth2SignInDialog`: **Another Device...**, shown only for a provider with a device code endpoint (Microsoft, not Google), stops the browser sign-in and starts this one on the same I/O thread (each start is an attempt with its own stop source; an earlier attempt's progress and end are ignored), then shows the address, the code (large, bold), its remaining time, **Copy Code**, **Copy Address** (with the code when the provider gives such an address) and **Use the Browser** to go back; the account check of 3.5 and Cancel as in the browser sign-in; a browser that cannot be opened suggests another device | `gmake -C Linux check` runs `oauth2-sign-in-test` (also: the steps and the code shown, no device endpoint, a client ID of the wrong form, the code refused, refused on the other device, expired, the code's lifetime over, AADSTS7000218, a cancellation); **live:** MP and MW signed in from a phone;<br>• **tried live 2026-12-11 (MP):** Microsoft's own consent page (`POST account.live.com/Consent/Update`) answers 400 "Bad request" after the code and the e-mail security code, on a phone and on the desktop, also with the tenant `consumers` and after the app's consent was removed ("Allow public client flows" is on); `oauth2-tool device --verbose` shows Microsoft answering `authorization_pending` to the end: not Mulberry's side; to try again later or with another account. Changed after it: the code in 16 pt with a box as tall as the font's line (20 pt in 30 px was cut off at 102 dpi), **New Code** (another code at once, the old attempt stopped), the remaining time shown a minute shorter than the provider's (clocks), the wait itself still the provider's | M |
| 6.2 | **Paste the final URL:** for remote X sessions, where the browser cannot reach Mulberry's loopback. The dialog accepts the URL the browser ends on (the "unable to connect" page) and extracts `code` and `state`;<br>• **done 2026-12-11, tried live the same day (G with the debug switch: pasted, two refusals, a normal run): OK:** the core's listener takes a pasted URL while it waits (`ListenerSettings::take_pasted`, checked every 100 ms on the waiting thread) and judges it as a browser's redirect (`ParsePastedRedirect`: the query after `?`, a fragment dropped, white space ignored, the authorization URL itself recognised; then `InterpretRedirect`: the state); the right state with a code or an error ends the wait, anything else is refused with one line (`pasted_refused`, never the URL or the code, which are never logged either) and the wait goes on; the wait also runs with the listener closed. `COAuth2SignIn::Run` passes it through (`Settings::take_pasted`; a refusal is the progress step `ePasteRefused`); the exchange uses the attempt's own redirect URI and PKCE verifier. The dialog, browser mode, in the place of the device code: "Browser on another computer? Paste the address it ends on after the sign-in:", a field and **Use Address** (Return), active while waiting for the browser; a refused address is said under the field; each attempt has its own box, emptied at the next. Debug switch `MULBERRY_OAUTH2_NO_LISTENER=1`: the listener is closed once its port is known (a line on standard error at the first sign-in), so only a pasted URL ends the sign-in | `gmake -C Libraries/OAuth2 check` (`TestPastedRedirect`: parsing, refusals reported, the code and the forged state never logged, an error pasted, the listener closed with and without a paste) and `gmake -C Linux check` (`oauth2-sign-in-test`: pasted after two refusals with the listener closed, the exchange with the attempt's redirect URI and verifier, the provider's error pasted, the time limit); **live:** G signed in with the listener disabled (debug switch), pasting the URL | S |
| 6.3 | **External token command:** moved to `NICETOHAVE.md` (N1) on 2026-12-11, with its detailed plan: Mulberry could no longer refresh the token or sign in again by itself, so it is implemented only on a feature request | — | — |
| 6.4 | **Error messages:**<br>• Google: `admin_policy_enforced`, `org_internal`, `invalid_rapt`, `access_denied`, the unverified-app cap;<br>• Microsoft: AADSTS65001 (consent), AADSTS90094 and AADSTS90095 (admin approval, with the admin-consent URL to copy), AADSTS50020, AADSTS700016 (wrong client ID or tenant), AADSTS50173 (password changed);<br>• Yahoo: `invalid_client` and unapproved scope;<br>• all point to the matching section of the registration guides;<br>• **done 2026-12-11, not yet tried live:** `COAuth2ErrorAdvice` (no GUI) gives, for a provider's error, one or two sentences on what it means and what to do, ending with `See "<section>" in register-<provider>.md.` (the guides' headings, word for word; the test checks them against the guides when the source tree is there). Google: `admin_policy_enforced`, `org_internal`, `invalid_grant` with and without `invalid_rapt`, `access_denied`, `invalid_client`/`unauthorized_client`, `redirect_uri_mismatch`; Microsoft by AADSTS code: 65001, 65004, 90094, 90095, 50020, 700016, 50059, 50011, 50173, 7000218, else by error (`invalid_grant`, `invalid_client`); Yahoo: `invalid_scope`, `invalid_client`. The token manager adds it after every failure it words (refresh, sign-in, device), so the logon errors and Sign In Now show it; the device sign-in's own AADSTS7000218 hint was removed (said once). An error the browser brings back now has its AADSTS code read from the description (`oauth2::FindAadstsCode`, made public). Errors the providers show only on their own page in the browser (never sent back: Google's `admin_policy_enforced`, `org_internal`, `access_denied` for a non-test user, the unverified client's user cap; Microsoft's "Need admin approval" AADSTS90094/90095, 65004, 50020, 700016, 50011; Yahoo's `invalid_scope`): **Problems...** in the sign-in dialog (browser mode) lists them with what to do and the guide's section; for Microsoft, **Copy Admin Address** copies the admin-consent address (`/<tenant>/v2.0/adminconsent`, the account's client ID, `redirect_uri=http://localhost`, the provider's scopes but OpenID Connect's; the tenant when it names a directory, else `organizations`), as in `register-microsoft.md` step 5; a browser sign-in without answer says that the provider may have shown an error page and where it is explained. The guides' troubleshooting tables got the new entries (Google `org_internal`, `invalid_rapt`, the unverified client's warning and user cap; Microsoft AADSTS50020 and the admin address). Tests: `oauth2-error-advice-test` (120 checks), the manager's and the sign-in's messages | **live where reproducible:** a wrong client ID (all providers); MW without consent (if the tenant requires it); others by mock-server tests | M |
| 6.5 | **Sign out:** "Sign Out" in the panel removes the refresh token from the keyring and, for Google, calls the revocation endpoint;<br>• **done 2026-12-11, not yet tried live:** core `oauth2::RevokeToken` (RFC 7009: a form with `token` only, as Google documents it; 200, or 400 `invalid_token` for a token already invalid, is a success; another answer an OAuth2 or HTTP error; the form field `token` is now redacted in the logs like the other secrets). `COAuth2Manager::SignOut` (not on the main thread): waits for a refresh or sign-in in progress (its tokens would otherwise be kept), forgets the refresh token and the access tokens of the provider and user (every service: one sign-in serves them all; the next quiet request gives "not signed in" without reading the keyring, an interactive one a sign-in), removes the keyring entry (read first if it was never loaded, for the revocation), then, if the user chose it, revokes the refresh token where the provider has a revocation endpoint (Google; Microsoft has none: the message says where to remove the access, `COAuth2ErrorAdvice::ManageAccess`, with the guide's "Revoking access" section). A failed revocation is said (eFailed) with the local removal done all the same. The panel: **Sign Out** beside Sign In Now, a confirmation saying what is removed and that every account of the user at the provider will ask to sign in at its next connection, then the manager's message; connections already open stay open until they close. **Changed the same day (developer's request): revoking is a choice**, for a sign-out meant to be temporary: where the provider can revoke (Google), the confirmation has **Sign Out** (this computer only: the grant stays at the provider; the message says how to revoke it later), **Sign Out and Revoke**, and Cancel; elsewhere (Microsoft) Sign Out and Cancel. Tests: core mock server (`/revoke`, already invalid, refused, HTTP 500, the token redacted), `oauth2-manager-test` `TestSignOut` (revoked and forgotten, the keyring's token when never loaded, no revocation endpoint, revocation failure, a refresh in progress first), `oauth2-error-advice-test` | **live:** G and MP: after sign-out the next connection asks to sign in; Google no longer lists the grant | S |

After stage 6: task 2.9, the audit test (moved here on 2026-12-04), to be discussed again in its full or light form (its row in stage 2).

### Stage 7: Yahoo (depends on Yahoo's answer)

| # | Task | Check | Size |
|---|---|---|---|
| 7.1 | **If Yahoo grants mail access:**<br>• the Yahoo provider entry is completed: endpoints; the app is registered as a public client with PKCE (guide), so no secret is sent; only if Yahoo issued a client secret anyway, it goes by HTTP Basic; redirect form as registered (Yahoo may require `https://`, see the guide);<br>• IMAP and SMTP with XOAUTH2 and OAUTHBEARER | **live:** Y IMAP, SMTP, POP | S–M |
| 7.2 | **If not:**<br>• Yahoo stays on app passwords;<br>• the Yahoo entry is marked "requires approved client";<br>• choosing OAuth2 for a Yahoo account without a client ID says so and points to the app-password section of the guide | **live:** Y with an app password still works (regression); OAuth2 selected without a client ID shows the message | S |

### Stage 8: other providers and discovery (optional, no test accounts here)

| # | Task | Check | Size |
|---|---|---|---|
| 8.1 | Yandex, Mail.ru and Zoho entries reviewed against current documentation; data-file override documented, so a user can test with their own client | unit tests only; marked "untested" | S |
| 8.2 | **Discovery and dynamic registration:**<br>• RFC 8414 metadata, and RFC 7628's `openid-configuration` in a failed OAUTHBEARER answer;<br>• RFC 7591 registration without a secret (the IETF `oauth-public` profile; Fastmail today);<br>• the registered client stored per server | mock server; live only if a Fastmail (trial) account becomes available | M–L |

### Stage 9: documentation and packaging

| # | Task | Check | Size |
|---|---|---|---|
| 9.1 | User documentation: choosing OAuth2, bring-your-own Google client (from `docs/oauth2/register-google.md`, rewritten for users), Microsoft work accounts and admin consent, Yahoo app passwords, the keyring passphrase, sign out | read through by the developer | S–M |
| 9.2 | **Packaging:**<br>• libcurl as a run-time dependency in every build (FreeBSD port, `build-freebsd.sh`, Debian files);<br>• xdg-utils as a recommended package;<br>• nlohmann/json's licence installed with the others;<br>• the system provider file installed into `${sysconfdir}/<app>/`. FreeBSD ports usually install configuration files as `.sample` (`@sample`), so local edits survive upgrades. The consequence: endpoint updates then do not reach an edited copy, so the documentation tells administrators to leave the system file unedited and to override in user files (accepted 2026-11-25; checked again when the port is written) | fresh-clone builds on FreeBSD and Linux; the installed file loads | S |
| 9.3 | Merge into `master` after a full pass of the live tests of stages 1–7 on all four accounts | test table filled in | S |

## 5. Effort

| Stage | Tasks | Estimate |
|---|---|---|
| 0 Preparation | registrations, account settings, baseline | 1–2 days, plus waiting for the Microsoft admin and Yahoo |
| 1 Core and test tool | 8 | 9–14 days |
| 2 Preparation in Mulberry: secret store, system keyring, keyring choice, passwords out of the preferences, starting without keyring | 9 | 12–19 days |
| 3 Authenticator and sign-in | 8 | 8–11 days (3.2 grew on 2026-12-02, split in three on 2026-12-03) |
| 4 Mail protocols | 6 | 7–11 days |
| 5 Google calendar and contacts | 3 | 3–5 days |
| 6 Fallbacks and messages | 4 (6.3 moved out) | 4–5 days |
| 7 Yahoo | 1 of 2 | 0.5–2 days |
| 8 Other providers, discovery | 2 (optional) | 3–6 days |
| 9 Documentation, packaging | 3 | 2–3 days |
| **Total without stage 8** | | **about 47–72 days (9–14 weeks)** |

This is slightly above the report's 6–8 weeks for three reasons: it now
includes the test tool, the mock-server tests, the keyring creation path and
the live-test time per task.

## 6. Decisions to take before the stage concerned

| # | Decision | Options | Proposal |
|---|---|---|---|
| D1 | JSON library (1.2) | jsmn (471 lines, tokens only), cJSON (3.5k lines), nlohmann/json (single header, about 25k lines, C++ API, exceptions) | **Decided 2026-11-25: nlohmann/json**, vendored, for OAuth2 and later for Graph, so one JSON library everywhere |
| D2 | Random and hash functions (1.2) | libsodium (already required by the keyring) or OpenSSL | **Decided 2026-11-25: libsodium** for randomness; SHA-256 from either |
| D3 | Provider settings (1.3) | built-in table; user file; system file; formats INI or JSON | **Decided 2026-11-25:** JSON files.<br>• System file `/usr/local/etc/<app>/oauth2-providers.conf.json`, installed with the application.<br>• User file `~/.config/<app>/oauth2-providers.conf.json` overrides it.<br>• Strict parsing by nlohmann/json; on a parse error the application reports it and exits.<br>• New configuration files go to `~/.config/mulberry/`; `~/.mulberry/` is moved there one day, outside this plan.<br>Details and proposals in section 7 |
| D4 | Keeping secrets (2.3–2.5) | (a) refuse without a keyring; (b) memory only; (c) the application keyring, created when needed; (d) a plain 0600 file; (e) the preferences file: rejected; (f) desktop keyring libraries (libsecret: GLib 106 MiB; KWallet, QtKeychain: Qt): rejected; (g) the system keyring through the Secret Service protocol spoken directly over libdbus-1 | **Decided 2026-11-25:**<br>• the store is found from what exists (the `.keyring` file, or the marker item in the system keyring; the record file `secret-store.conf.json` was dropped on 2026-11-29, task 2.5), never from a "first run" guess; when nothing is found and a system keyring is available, the user chooses **(g) the system keyring or (c) the application keyring**; otherwise (c) is offered directly;<br>• the application keyring's passphrase must satisfy the policy of task 2.5 (8+ characters, lower and upper case, a digit); an existing keyring with a weaker passphrase gives an alert with Continue or Change Passphrase, never a forced change;<br>• (b) only when the user cancels the question, while nothing is stored yet: the question comes again each time a password or token is to be saved, and a second Cancel shows an alert, then keeps that secret in memory for the session;<br>• a chosen keyring that cannot be opened (system keyring not available, passphrase dialog closed) gives Retry or Quit: no continuing without secrets, no silent switch to the other store;<br>• `--no-keyring` (2.8, decided 2026-11-30; the safe mode `--safe-mode` is deferred) opens no keyring and keeps secrets in memory for the session;<br>• the same choice is offered by the migration of passwords saved in the preferences (2.7);<br>• macOS (Keychain, `SecItem` API in Security.framework; Mulberry already has a Keychain password manager on the older `SecKeychain` API) and Windows (Credential Manager, whose secrets hold at most 2,560 bytes, or a DPAPI-encrypted file) need no extra library either; they are notes for the FLTK cross-platform port, not tasks of this plan |
| D5 | Microsoft redirect (1.5, 0.2) | `http://localhost` (registered in the portal; the port is ignored), `http://127.0.0.1` (manifest only; whether the port is ignored is not documented) | **Decided 2026-11-25: `http://localhost`**, the listener on 127.0.0.1 and ::1 |
| D6 | Automatic choice of OAuth2 for known servers (3.2) | never; propose it when creating an account for gmail.com, outlook.com, office365.com and similar; switch existing accounts | **Decided 2026-11-25: propose for new accounts only**; existing accounts are never switched |
| D7 | `oauth2-tool` installed or test-only | install as a helper (also usable as a token command, `NICETOHAVE.md` N1); keep it in the build tree | **Decided 2026-11-25: build tree only for now**, to be reviewed at stage 9 |
| D8 | Microsoft client ID for releases (after this plan) | the developer's test registration; a project registration (publisher verification); bring your own as for Google | **Decided 2026-11-25:** chosen before 9.3; the code supports all three. Work tenants with the default consent policy need admin consent for any client except six listed mail apps (Thunderbird among them), whichever option is chosen |
| D9 | Google client for releases (after this plan) | bring your own (Personal mode makes it simple for one user); a project client with yearly verification (and CASA if Google asks) | **Decided 2026-11-25: bring your own for now**; the code supports both |

## 7. Provider configuration files (decision D3)

*Decided 2026-11-25 by the developer: the JSON format, the two locations and
their priority, strict parsing, and exit on error. The details below were
proposed by the plan and accepted the same day.*

### Locations and priority

| Order | File | Written by |
|---|---|---|
| 1 (lowest) | `${sysconfdir}/<app>/oauth2-providers.conf.json`: `/usr/local/etc/mulberry/oauth2-providers.conf.json` with the default prefix on FreeBSD; `/etc/mulberry/…` for Linux packages built with `--sysconfdir=/etc` | Installed with the application, from `Libraries/OAuth2/data/` |
| 2 | `~/.config/<app>/oauth2-providers.conf.json`, that is `~/.config/mulberry/…` today; `$XDG_CONFIG_HOME/<app>/` when that variable is set, as the XDG specification says | The user, by hand |
| 3 (highest) | The account's own fields in the preferences (client ID, client secret, tenant) | The OAuth2 panel (task 3.2) |

**Client secrets** (decided 2026-11-28) are never in the preferences file. An
account's own secret is in the keyring, under
`oauth2-client-secret:<provider>:<client ID>`: one entry per client, shared
by every account using that client, so several Google accounts on one
client share it. The secret used for a (provider, client ID) is looked up in
the keyring first, then in the provider files. A secret in the user file can
be moved to the keyring by the user, from an account's panel (task 3.6).

`<app>` is the application identity's name (rule of section 3), so a fork
reads its own folders. The existing `~/.mulberry/` folder is left as it is.
Moving the rest of the configuration to `~/.config/<app>/` is a later task,
outside this plan.

### Format

```json
{
  "version": 1,
  "providers": {
    "google": {
      "name": "Google",
      "hosts": ["imap.gmail.com", "smtp.gmail.com", "pop.gmail.com",
                "apidata.googleusercontent.com", "www.googleapis.com"],
      "domains": ["gmail.com", "googlemail.com"],
      "authorization_endpoint": "https://accounts.google.com/o/oauth2/v2/auth",
      "token_endpoint": "https://oauth2.googleapis.com/token",
      "revocation_endpoint": "https://oauth2.googleapis.com/revoke",
      "scopes": {
        "mail": ["https://mail.google.com/"],
        "calendar": ["https://www.googleapis.com/auth/calendar"],
        "contacts": ["https://www.googleapis.com/auth/carddav"]
      },
      "redirect": "http://127.0.0.1",
      "pkce": true,
      "sasl": ["OAUTHBEARER", "XOAUTH2"],
      "client_id": "",
      "client_secret": ""
    }
  }
}
```

A user file for the tests then holds only what differs:

```json
{
  "version": 1,
  "providers": {
    "google":    { "client_id": "….apps.googleusercontent.com", "client_secret": "…" },
    "microsoft": { "client_id": "00000000-0000-0000-0000-000000000000", "tenant": "common" }
  }
}
```

The exact key list is fixed in task 1.3 and documented in
`Libraries/OAuth2/README.md`.

### Merging

- Providers are matched by their identifier (`google`, `microsoft`…).
- Within a provider, each key of the user file replaces the system file's
  value. Objects such as `scopes` merge key by key; arrays such as `hosts`
  are replaced whole.
- A provider found only in the user file is a new provider. After merging it
  must contain every required key.
- `"enabled": false` hides a provider of the system file.

### Strict parsing and checks

- **Syntax:** RFC 8259 JSON as parsed by nlohmann/json, with comments not
  allowed (`ignore_comments` false). Trailing commas, single quotes and
  unquoted keys are errors, as the library already treats them.
- **Duplicate keys:** nlohmann/json silently keeps the last of two identical
  keys in an object. A parser callback detects them and reports an error,
  because a duplicate in a hand-edited file is almost always a mistake.
- **Schema, checked by our code after parsing:**
  - `version` must be 1;
  - unknown keys are errors, so a typo such as `clientid` is not silently
    ignored;
  - every value must have the right type;
  - provider identifiers use `[a-z0-9-]`;
  - endpoints must be `https://` URLs;
  - the redirect must be an `http://` loopback address;
  - after merging, every enabled provider has its required keys.
- **Comments:** JSON has none, so a key `"_comment"` holding a
  string is accepted and ignored at any level.

### File permissions (decided 2026-11-25: warnings only)

The user file may hold client secrets. Whoever can change either file can
redirect sign-ins and tokens to another server, because the endpoints are in
it. Before parsing, both files and their folders are checked, as `ssh` checks
its files. **Every finding is a warning; the application never exits because
of permissions.** For the user's own files the warning offers to fix them:

| File | Warned when | Fix offered |
|---|---|---|
| User file `~/.config/<app>/oauth2-providers.conf.json` | readable or writable by group or others (mode not `0600`/`0400`); not owned by the user; the folder `~/.config/<app>/` writable by group or others; a symbolic link pointing outside the user's home | file mode set to `0600`, folder `go-w` removed (`chmod 700` when it holds nothing else). Not possible for a file owned by another user or a symbolic link: the warning then says what to do by hand |
| System file `${sysconfdir}/<app>/oauth2-providers.conf.json` | not owned by root; writable by group or others; its folder writable by group or others (world-readable is normal: no user secrets) | none (needs root); the warning gives the commands for the administrator |

- **In Mulberry** (task 3.2a): one dialog at startup listing every finding, with the
  buttons **Fix Permissions** (only when something is fixable) and
  **Continue**. After a fix the files are checked again; anything left is
  shown once more, then the application continues.
- **In `oauth2-tool`:** the warnings on standard error, with the `chmod`
  commands; `oauth2-tool --fix-permissions` applies the fixes.
- **Same check and fix** for the other files holding secrets or the keyring
  choice, required to be `0600`: Mulberry's `.keyring` and the token files of
  `oauth2-tool` (the record file `secret-store.conf.json` was dropped on
  2026-11-29, task 2.5).
- Files created by the application are always created with mode `0600`
  (folders `0700`), so the warning only appears for files edited or copied
  by hand.

### Errors

- **When:** both files are read **once, at startup**, before any window or
  account is opened.
- **The message** names the file, the line and column (computed from the
  library's byte offset) and the problem, for example:
  `~/.config/mulberry/oauth2-providers.conf.json:14:7: unknown key "clientid" in provider "google"`.
- **What happens:**
  - Mulberry shows the message in an error dialog, or on standard error when
    no display is available, then **exits** with a non-zero status;
  - `oauth2-tool` prints it on standard error and exits with status 2.
- **Consequence, intended:**
  - a mistake in the user file prevents the start until the file is fixed or
    removed;
  - a broken system file blocks every user, which is why `gmake check`
    validates the shipped file.
- **Missing files:**
  - A missing user file is normal.
  - A missing system file is not a parse error: the application starts, and an
    OAuth2 account reports "OAuth2 provider configuration not found (expected
    at …)" when used.
- **Running from the build tree:** the program is not installed
  there, so the system file can be given explicitly:
  - `oauth2-tool --system-config <file>`;
  - for Mulberry, an environment variable whose name is derived from the
    application identity, `MULBERRY_OAUTH2_SYSTEM_CONFIG` today.

## 8. Live test record

Filled in during the work. No client ID, secret, password or token is
written here: those stay in the user provider file and the keyring.

### Registrations and accounts

Filled in at stage 0 (tasks 0.1–0.4), following the guides in `docs/oauth2/`.

| Item | Value | Date |
|---|---|---|
| G: Google project name | mulberry-test-oauth | 25/11/2026 |
| G: audience (Personal mode or External) | Personal | 25/11/2026 |
| G: APIs enabled; billing asked for (yes/no) | Gmail, CalDAV, CardDAV enabled; billing: no | 25/11/2026 |
| G: `…/auth/carddav` scope accepted, or `…/auth/contacts` used | `/auth/carddav` | 25/11/2026 |
| G: second project for task 4.3 (External, Testing), if created | | |
| Microsoft: directory where the app is registered | Azure free | 25/11/2026 |
| Microsoft: manifest accepted `http://127.0.0.1` (yes/no) | yes | 25/11/2026 |
| MP: IMAP and POP turned on in Outlook.com | yes | 25/11/2026 |
| MW: consent state (user consent, admin consent granted, request pending) | **refused**: the sign-in from Mulberry ended with AADSTS65004 (consent not given: the user cannot consent to IMAP/POP); admin consent asked and refused on 07/12/2026 (access to the organisation's mailboxes restricted after a security incident). **MW dropped** (section 2) | 07/12/2026 |
| MW: mailbox settings (IMAP, POP, Authenticated SMTP) | — (MW dropped) | 07/12/2026 |
| MW: SMTP AUTH blocked tenant-wide or by security defaults (yes/no) | — (MW dropped) | 07/12/2026 |
| Y: app password created | later | 25/11/2026 |
| Y: Yahoo app created; redirect form accepted | later | 25/11/2026 |
| Y: mail access request sent; Yahoo's answer | later | 25/11/2026 |

### Baseline mechanisms

Filled in at task 0.5: what each server advertises before any OAuth2 code
(`openssl s_client`, then `CAPABILITY`, `EHLO`, `CAPA`).

| Server | IMAP `AUTH=` | SMTP `AUTH` | POP3 `SASL` | Date |
|---|---|---|---|---|
| Gmail (`imap.gmail.com:993`, `smtp.gmail.com:587` and `465`, `pop.gmail.com:995`) | XOAUTH2, PLAIN, PLAIN-CLIENTTOKEN, OAUTHBEARER; SASL-IR | LOGIN, PLAIN, XOAUTH2, PLAIN-CLIENTTOKEN, OAUTHBEARER, XOAUTH (same on 587 and 465) | PLAIN, XOAUTH2, OAUTHBEARER; `USER` also | 25/11/2026 |
| Outlook.com (`outlook.office365.com:993`/`995`, `smtp-mail.outlook.com:587`) | **XOAUTH2 only**; `LOGINDISABLED`; SASL-IR | LOGIN, XOAUTH2 | **XOAUTH2 only**; no `USER` | 25/11/2026 |
| Office 365 (`outlook.office365.com:993`/`995`, `smtp.office365.com:587`) | as Outlook.com (same IMAP and POP servers) | LOGIN, XOAUTH2 | as Outlook.com | 25/11/2026 |
| Yahoo (`imap.mail.yahoo.com:993`, `smtp.mail.yahoo.com:587` and `465`, `pop.mail.yahoo.com:995`) | PLAIN, XOAUTH2, OAUTHBEARER; SASL-IR | PLAIN, LOGIN, XOAUTH2, OAUTHBEARER (same on 587 and 465) | PLAIN, XOAUTH2 (no OAUTHBEARER); `USER` also | 25/11/2026 |

What this shows:

- **Microsoft IMAP and POP already refuse passwords** before login:
  `LOGINDISABLED` and only `AUTH=XOAUTH2` on IMAP, only `SASL XOAUTH2` and
  no `USER` on POP. Today's Mulberry cannot read MP or MW mail at all;
  OAuth2 (stage 4) is the only way. Microsoft SMTP still lists `LOGIN`, until
  Basic authentication for SMTP AUTH is disabled by default at the end of
  December 2026.
- **No Microsoft server offers OAUTHBEARER**: XOAUTH2 is the mechanism for
  MP and MW everywhere (tasks 4.1, 4.4, 4.5).
- **Gmail offers OAUTHBEARER on IMAP, SMTP and POP**, so task 4.2 can test
  it on all three; Yahoo offers it on IMAP and SMTP but not on POP.
- Gmail SMTP also lists the old `XOAUTH` (OAuth 1.0) mechanism; Mulberry
  ignores it.

### Test results

✓ passed, ✗ failed with a note, — not applicable; MW: dropped on 2026-12-07
(section 2), its column stays empty.

| Task | G | MP | MW | Y | Date | Notes |
|---|---|---|---|---|---|---|
| 0.5 baseline | | | | | | |
| 1.6 login | ✓ | ✓ | dropped | — | 26/11/2026 | G: login, calendar unticked shown as "not granted", refresh (calendar left out, refresh token unchanged), wrong client ID refused before the browser (`invalid_client`). One unexplained Google `invalid_request` (only "flowName=GeneralOAuthFlow") on the first try; the identical retry worked (`tests/google-error-decode.sh` reads the reason if it recurs). MP: login, refresh (refresh token replaced each time). Microsoft checks the code before the client, so the invalid-code check let a wrong client ID through: fixed with `client_id_format` (offline) and `client_check` "device_authorization" (AADSTS50059/700016), then passed. Y: stage 7 |
| 1.7 device | — | ✓ | dropped | — | 27/11/2026 | MP: code entered on another device, tokens saved; `refresh` with the saved token works. "Allow public client flows" turned on in the registration (AADSTS7000218 otherwise). A refusal could not be tested live: Microsoft's page offers no Cancel; covered by the mock tests (`access_denied`, `authorization_declined`, `expired_token`, `slow_down`, expiry, Ctrl-C) |
| 1.8 imap/smtp-check | ✓ | ✓ | dropped | — | 27/11/2026 | G: IMAP and SMTP with OAUTHBEARER and XOAUTH2, `--bad-token` decoded. MP: SMTP (XOAUTH2) at once; IMAP (XOAUTH2) **intermittent**: 4 successes in 11 runs, the failures answer `AUTHENTICATE` with "NO User is authenticated but not connected." (token accepted, mailbox not attached). Same on outlook.office365.com and imap-mail.outlook.com; it depends on the Microsoft front end named in the greeting (failed: MR1P264CA0130, worked: MR1P264CA0204), as in Microsoft Q&A 5673167 (no Microsoft answer). Thunderbird sends the same command (XOAUTH2 inline) and works on the same mailbox, probably by reconnecting. Stage 4: retry on a new connection after this reply |
| 3.4 sign-in in Mulberry | | | | | | |
| 4.1 IMAP | | | | | | |
| 4.3 IMAP over time | | | | | | |
| 4.4 SMTP | | | | | | |
| 4.5 POP3 | | | | | | |
| 5.1–5.3 CalDAV/CardDAV | | — | — | — | | |
| 6.1 device in Mulberry | — | | | — | | |
| 6.2 paste URL | ✓ | — | | | 2026-12-11 | with `MULBERRY_OAUTH2_NO_LISTENER=1`: pasted, two refusals; normal run unchanged |
| 6.5 sign out | | | | | | |
| 2.4–2.5 keyring choice | — | — | — | — | 29/11/2026 | 2.4 (system keyring): **KeePassXC** ✓ live (items stored and read back with the right attributes, unlock prompt and Cancel, Mulberry responsive while waiting, encrypted session, items from the plain-session period read back); **gnome-keyring** ✓ automatic tests only (real daemon on a private bus, checked with `secret-tool`), not tried as the desktop keyring; **KWallet** later, in a VM. 2.5 (choice at start): not yet. Columns G/MP/MW/Y do not apply: no provider account involved |
| 2.8 no keyring | — | — | — | — | | `--no-keyring`: no keyring opened, secrets in memory |
| 7.x Yahoo | — | — | — | | | |
