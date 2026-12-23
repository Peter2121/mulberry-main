# Nice to have: designed, not implemented

Features that were planned and designed, then set aside because few users
need them or because they weaken a guarantee Mulberry otherwise gives. Each
entry keeps enough detail to be implemented later without redoing the
analysis.

**Implemented only on a feature request.** To ask for one, open an issue
naming the entry (N1, N2…) and describing your use. The decisions marked
*to take* are settled at that time, with the person asking.

---

## N1. External OAuth2 token command

*From `OAUTH2-PLAN.md`, task 6.3; moved here on 2026-12-11.*

Per account, a command that prints an OAuth2 access token. Mulberry sends
that token to the server instead of signing in and refreshing tokens
itself, as mutt (`imap_oauth_refresh_command`) and aerc (`source-cred-cmd`,
`outgoing-cred-cmd`) do.

### Why it is not implemented

- **Mulberry can no longer refresh the token or sign in again by itself.**
  When the server refuses a token, Mulberry can only run the command again
  and report its failure. The sign-in, its error messages, the account check
  (task 3.5) and Sign Out (6.5) are all out of its hands.
- Few users need it: mostly people who already run a token manager for
  other mail programs.

### Who would use it

1. **A token manager shared between mail programs:** `pizauth`
   (`pizauth show <account>`), `oama` (`oama access <address>`), mutt's
   `mutt_oauth2.py <token file>`. Mulberry would join an existing setup
   instead of signing in a second time.
2. **An organisation that blocks Mulberry's sign-in** (a Microsoft 365
   tenant requiring admin approval for unknown apps, a Google Workspace
   allowing only approved apps) but approves some other token tool. The
   command moves the registration problem out of Mulberry; it does not
   solve it.
3. **A provider Mulberry has no registration for,** with the user's own
   registration and script.
4. **Debugging:** a known token (for example from `oauth2-tool`) separates a
   token problem from a protocol problem.

### Behaviour

- The account's authentication stays **OAuth2**; a non-empty *token
  command* replaces Mulberry's own token handling for that account only.
- At each logon (mail, CalDAV, CardDAV) Mulberry needs a token:
  1. the token from the command, kept in memory, if there is one;
  2. otherwise the command is run; its token is kept in memory.
- **The server refuses the token:** the token is forgotten, the command is
  run **once** more and the logon retried with its token; a second refusal
  ends the logon with the server's answer and "the token from the token
  command was refused". No sign-in dialog, no refresh.
- Microsoft's "authenticated but not connected" (task 4.1b) is retried on
  new connections as for any OAuth2 account; it is not the token's fault.
- **Sign In Now** in the panel runs the command and says
  "Got a token from the token command (N bytes)." or the failure.
- **Sign Out** (6.5) forgets the token in memory and says that the command's
  own sign-in is not changed.
- Nothing is written to the keyring: no refresh token, no client secret.

### The command

- **No shell.** The command is an argument list, run with `posix_spawnp`
  (as the browser launch, `Libraries/OAuth2/src/Browser.cpp`). A user who
  wants a pipeline writes a script.
- **Input and output:** standard input is `/dev/null`; standard output and
  standard error are read through pipes (at most 64 KB each; more is an
  error).
- **The token:** exit status 0, and the first line of standard output,
  blanks at its ends removed: printable ASCII, no space, 1 to 16384 bytes.
  The rest of the output is ignored.
- **Environment:** Mulberry's own, plus `<APP>_OAUTH2_USER` (the account's
  user), `<APP>_OAUTH2_PROVIDER` (the provider ID) and `<APP>_OAUTH2_SERVICE`
  (`mail`, `calendar`, `contacts`), so that one script can serve every
  account. `<APP>` comes from the application identity, never written as
  "MULBERRY" in the code (`OAUTH2-PLAN.md`, section 3).
- **Time limit:** 30 seconds by default (*to take:* a per-account setting
  up to 5 minutes, for tools that open a browser themselves). On the time
  limit, or when the logon is cancelled (stop token) or the application
  quits, the command's process group gets SIGTERM, then SIGKILL after 2
  seconds (`posix_spawnattr_setpgroup`, `kill(-pgid, …)`), and is reaped.
- **Failure messages:** the exit status or signal, and the first line of
  standard error (at most 200 characters). The token is never in a message.

### Where the command is stored

*To take.* The command is not a secret, but it is code run on this
computer. A preference file can come from a remote preference server
(IMSP/ACAP) or be copied from another person, so a command read from it must
not run unchecked. Two choices:

- **A. Local file (recommended):** `~/.config/<app>/oauth2-token-commands.json`,
  mode 0600 with the same permission warnings as the provider file
  (`OAUTH2-PLAN.md`, section 7). Keyed by provider and user:

  ```json
  {
    "version": 1,
    "commands": [
      { "provider": "google", "user": "a@example.com",
        "command": ["pizauth", "show", "gmail"], "timeout": 30 }
    ]
  }
  ```

  The preference file is unchanged; the panel shows and edits the entry of
  the account (written to the local file, not to the preferences).
- **B. In the preferences, confirmed locally:** a new item of
  `CAuthenticatorOAuth2` (written after the tenant, before the future items:
  older versions keep it as a future item). Before the first run of a given
  command on this computer, a dialog shows it and asks; the SHA-256 of the
  accepted command is kept in `~/.config/<app>/trusted-token-commands`. A
  changed command asks again.

### Implementation steps

1. **Core** (`Libraries/OAuth2`, no Mulberry or JX): `TokenCommand.h/.cpp`,
   `bool RunTokenCommand(const std::vector<std::string>& argv,
   const std::vector<std::pair<std::string, std::string>>& extra_env,
   long timeout, std::stop_token stop, std::string& token, TokenError& error)`.
   Blocking; called on an I/O thread. Errors as `TokenError` (kind `Config`
   for a command that cannot start, `Timeout`, `Cancelled`, `Protocol` for
   bad output) with one readable line.
2. **Storage:** choice A or B above; for A, `COAuth2TokenCommands`
   (reading, writing, permission check), tested like `COAuth2Providers`.
3. **Token manager:** `COAuth2Manager::Request` gets the command (argument
   list and time limit). `GetAccessToken` with a command: the token in
   memory, else the command, run on the manager's own thread (callers join
   a pending run as they join a refresh); `eQuiet` and `eInteractive` behave
   alike (nothing interactive), `eForceSignIn` runs the command again.
   `InvalidateAccessToken` forgets the token. The "token from a sign-in
   refused" paths of `CINETClient::Logon`, `CSMTPSender::SMTPBegin` and
   `COAuth2HTTPAuthorizer` get a "token from the command refused" outcome:
   one new run, then the failure.
4. **Logs:** `OAuth2: token <8 hex of its SHA-256> (from the token command)`,
   as the other sources; the command line may be logged, never the output.
5. **Panel** (`CPrefsAuthOAuth2`): a "Token command:" field with a short
   note ("Replaces the sign-in: the command prints the access token");
   when set, the client ID, client secret and tenant fields are deactivated.
   The command is edited as one line: arguments separated by spaces, double
   quotes around an argument with spaces, `\"` and `\\` inside quotes.
6. **Documentation:** a section in the user guide with the three examples
   of "Who would use it" and the security note.

### Checks

- **Core** (`gmake -C Libraries/OAuth2 check`, shell scripts in
  `tests/`): a token printed; blanks and a second line ignored; empty
  output; a space or a control character in the token; exit status 1 with
  standard error shown; killed by a signal; the time limit (a script
  sleeping, and its child, both gone afterwards); a stop while running;
  64 KB exceeded; a command that does not exist; the environment variables
  received; the token absent from every message.
- **Manager** (`oauth2-manager-test`): callers joining one run; a refusal
  runs the command once more, a second refusal fails without a sign-in;
  `eForceSignIn` runs it again; no keyring write.
- **Storage** (choice A): file missing, unreadable, wrong permissions,
  bad JSON, two entries for one account.
- **Live:** G (IMAP, SMTP, CalDAV) through a script printing the token of
  `oauth2-tool refresh <address> --show-token`; the same script made to
  print a wrong token once (the second run succeeds) and always (the
  failure shown, no sign-in dialog); MP through the same script.

### Effort

M (1–2 days): the core function and its tests half a day, storage and the
manager a day, the panel and the live checks half a day. (Estimated S in
`OAUTH2-PLAN.md` before the storage question was raised.)

---

## N2. Background load batches sized for a target time

*From `ASYNC-HARMONIZATION-PLAN.md`, task C5 step 6; set aside on
2026-12-21 for the simpler threshold (doubled under 0.7 s).*

The background load of a sort (C5) fetches envelopes and References in
batches; a command or a row request waits for the batch running. Today the
size doubles when a batch takes under 0.7 s and halves over 2 s
(`CMboxEnvelopeLoader::sLoadGrowBelow`, `sLoadShrinkAbove`). The threshold
fits today's Gmail timings; a slightly slower server stalls at a smaller
size again (as at 500 with the former 0.5 s).

### Behaviour

- The next size is the current size × (target ÷ time the batch took),
  limited to at most double and at least half, between 100 and 2,000
  (`sLoadBatchMin`, `sLoadBatchMax`). The first batch stays at 250
  (`sLoadBatchFirst`: it competes with the mailbox's opening).
- One tuning value, `sLoadTarget` (1 s), replaces `sLoadGrowBelow` and
  `sLoadShrinkAbove`.
- Measured on Gmail 2026-12-21: 500 envelopes in 0.55 s give about 900,
  1,000 in 1.03 s about 970; References (faster) settle near 1,300; a
  server spike (1,000 in 4.3 s) halves the size, the next normal batch
  grows it back.

### The trade-off (Gmail, 2026-12-21)

| Target | Share spent fetching | 6,000 envelopes | A click waits, average / worst |
|---|---|---|---|
| 0.5 s | about 75 % | about 7.5 s | 0.25 s / 0.5–0.7 s |
| 1 s | about 85 % | about 6.5 s | 0.5 s / about 1 s |
| 2 s | about 92 % | about 6.0 s | 1 s / about 2 s |

Each batch costs about 0.1 s of command time plus 0.05–0.1 s of hand-over
on the main thread, while the connection is idle.

### Implementation

- `CMboxEnvelopeLoader::EndLoadBatch`: the size computed from
  `batch.mCaptureTook` as above (a time of zero counted as the minimum
  measurable, so no division by zero).
- `TestLoadAdaptive` rewritten (`mbox-loader-test`, fake backend with
  `mCaptureSleep`): slow batches shrink by at most half down to the
  minimum; fast ones grow by at most double up to the maximum; a batch at
  the target keeps its size.
- Live: the timing log's batch sizes on Gmail, a large and a small mailbox.

### Effort

S (half a day with the tests and the live check).

---

## N3. Acting on a message still loading without waiting (task C7)

*From `ASYNC-HARMONIZATION-PLAN.md`, task C7; set aside on 2026-12-22 for
C8 (the mailbox's opening), which removes the long freezes.*

Since C6 the message list never waits: a row whose message has no envelope
yet shows "Loading..." and fills in shortly after (about 0.3-0.5 s after a
scroll stops). Some actions on such a row need the message's envelope at
once and still get it the old way: they ask the envelope loader and the
window waits (`CMbox::GetCacheMessage` → `CacheMessage` → the loader's
`RequestAndWait`, a busy wait: repaints, but no clicks or typing; the busy
dialog after a few seconds).

### When it is seen

- Clicking a "Loading..." row: its preview waits (0.1-0.5 s, up to about
  1 s when a batch runs, more on a slow server); `CMailboxTable::
  PreviewMessage` path in `CMailboxTableCommon.cpp` (around line 232).
- Arrow keys onto rows not loaded yet: each step may wait so.
- Reply, forward, opening a message window on such a row: the same wait
  before the action starts.
- Flags (mark read, delete) do not need the envelope: no wait from this.

Rare in practice: it needs a click or a key on a row while it still says
"Loading...".

### Behaviour

- **The preview** (the common case): shows "Loading..." and fills in when
  the message arrives; the request goes first in the loader's queue
  (`Request`, not `RequestAndWait`), the preview redrawn on `eRowsFetched`
  if its message is still the one selected.
- **The commands** (reply, forward, open, print...): each split into "ask
  for the message" and "continue when it arrives" (a pending action per
  window, cancelled if the selection changes or the window closes);
  started at once when the message is there already.

### Implementation

- The preview: `CMailboxTableCommon` (the preview's message not fully
  cached: request, show a placeholder, remember the UID; on the views'
  `eRowsFetched`: preview again if the same UID is still selected).
- The commands: a small "when cached" helper on `CMbox` (a UID list and a
  continuation, posted on the main thread after the fetch, dropped if the
  mailbox closes); the callers in `CMailboxTableCommon` / the message
  window opening moved to it one by one.
- Tests: the helper with the loader's fake backend (continuation run once,
  dropped on close); live: click and arrow onto "Loading..." rows on a
  large Gmail mailbox, reply on one.

### Effort

S for the preview only (half a day); M for the commands too (2-3 days).
