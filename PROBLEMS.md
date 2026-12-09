# Known problems, to fix later

Found during the memory-safety review of 2026-12-07, after the heap
corruption in `CRFC822::TextFrom1522` (fixed). The fixes that did not change
behaviour or design were applied the same day; the problems below need a
design decision first.

---

Valgrind runs: `tools/start-valgrind.sh [--track-origins]` starts
`Linux/mulberry` (the unstripped build of this repository) under memcheck,
with the report in `~/.mulberry/Logs/valgrind.<pid>.log`. Quit any other
Mulberry first: both use `~/.mulberry`.

---

## 1. Stale message numbers when another client expunges (wrong message fetched or deleted)

### What happens

A command addresses messages by their **sequence numbers**, computed by the
caller from the current message list. The command then leaves IDLE before it
is sent. Leaving IDLE processes the responses the server queued during IDLE;
an `EXPUNGE` among them removes a message and **shifts the numbers of every
later message by one**. The command then goes out with the numbers computed
before the shift, and addresses the wrong messages.

### Where

- `CINETClient::INETStartSend` (`Sources_Common/Mail/INET_Clients/CINETClient.cpp`)
  starts with `ExitIdleIfActive()`.
- `CIMAPClient::ExitIdleIfActive` → `_EndIdle` sends `DONE` and runs
  `INETProcess()` (`CIMAPClient.cpp`, around line 4440), which parses the
  queued untagged responses: `* n EXPUNGE` → `CMbox::RemoveMessage`, which
  deletes the `CMessage` and erases it from the list; `* VANISHED` →
  `RemoveMessageUID`; `* n EXISTS` → new-message processing and incoming
  filters.
- The callers compute the numbers before calling `INETStartSend`:
  - `CIMAPClient::_FetchItems`: `sequence = CSequence(nums)` and
    `msgnum_txt = sequence.GetSequenceText()` come before
    `INETStartSend("Status::IMAP::Fetching", ...)`; `nums` itself was built by
    `CMbox::CacheMessage` from the table rows.
  - `CIMAPClient::_SetFlag` has the same order (sequence first, then
    `INETStartSend`); it is reached from `CMailboxTable::DoFlagMailMessage`
    (Delete key, flag commands).
  - Any other command built from message numbers (copy, move, partial
    fetches) has the same shape.

### Consequences

- **STORE on the wrong message.** Pressing Delete (or setting a flag) right
  after another client expunged messages with lower numbers marks
  `\Deleted` on a different message. A later Expunge (or Shift-Delete /
  Ctrl-Shift-Delete) then removes that message: **data loss**.
- **FETCH result applied to the wrong message.** The answer
  `* N FETCH (ENVELOPE ... BODYSTRUCTURE ...)` is stored on whatever message
  is now number N, which may be fully cached and on screen.
  `SetEnvelope`/`SetBody` delete its envelope and body tree
  (`CMessage::SetBody` deletes `mCache->mBody`); the message view and the
  parts table (`CMessageView::mCurrentPart`, `mPartsTable->SetBody(...)`)
  still point into the freed tree → use-after-free on the next repaint or
  click. There is no check that the UID in the FETCH response matches the
  message it is stored on.
- The same mechanism lets a body tree be replaced while
  `CMessage::ReadPart` is between `ReadAttachment` and its use of
  `attach->GetData()`.

### When

Only when responses are waiting at the moment a command starts: the account
uses IDLE (or responses arrive between commands), and another client (phone,
webmail) expunged messages since the last processed response. Gmail and
Dovecot both send such responses. The window is the time between the remote
expunge and Mulberry's next processing of the connection; scrolling into
rows not yet loaded or pressing Delete in that window triggers it.

### Proposed fix

**Leave IDLE before message numbers are computed**, not inside
`INETStartSend`: one "prepare" step at the start of each operation that
addresses messages by number (`CMbox::CacheMessage`, the flag, copy, move and
fetch entry points in `CMboxProtocol`), which ends IDLE and processes what is
queued, so the numbers are taken from the up-to-date list. `INETStartSend`
keeps its `ExitIdleIfActive()` as a safety net, and could additionally
detect that it processed an `EXPUNGE`/`VANISHED` and abort the command (an
exception the callers already handle as a failed command), so that a missed
caller fails safely instead of hitting the wrong message.

Alternative: send these commands as `UID FETCH` / `UID STORE` / `UID COPY`
with UIDs taken from the `CMessage` objects. UIDs do not shift, so the order
no longer matters; but every command builder that uses sequence numbers
changes, and the response handling must map UIDs back to messages.

Either way, storing FETCH data should check the UID in the response against
the message it is stored on, and ignore a mismatch.

### How to test (Valgrind, `tools/start-valgrind.sh`)

Use a **test mailbox** (this can delete the wrong message). With IDLE on,
expunge several older messages from another client; within a few seconds
scroll Mulberry to rows not yet loaded, or select a message below them and
press Delete. Check which message got the deleted mark; Valgrind reports an
invalid read in the message view or parts table if a displayed body was
replaced.

---

## 2. Dragging messages passes raw `CMessage*` pointers

### What happens

`CMailboxTable::RenderSelectionData` (`Linux/Sources/Application/Mailbox/CMailboxTable.cpp`)
answers a drag of the flavour `CMulberryApp::sFlavorMsgList` with a
`CMessageList*` of raw `CMessage*` pointers (`seldata->SetData(type,
msgs.release(), sizeof(CMessageList*))`). The drop target uses those
pointers later, when the drop happens:

- `CServerTable` (copy/move to a mailbox),
- `CMailboxInfoTable` (drop on another mailbox window),
- `CFileTable` and `CLetterTextEditView` (attach or quote messages in a draft),
- `CAddressTable` and `CGroupTable` (capture addresses).

Between the start of the drag and the drop the event loop runs (the drag
itself is a sequence of X events), so the periodic mail check, IDLE
processing or another window can expunge or uncache those messages. The drop
then dereferences freed `CMessage` objects, or messages whose envelope and
body were uncached. Drop targets that do network work per message (copy to
another server, reading the text for a draft) widen the window.

The drag-as-text path in the same function now re-checks each message
(fixed); the message-list flavour cannot, because the check has to happen in
each drop target.

### Proposed fix

Change the drag data to identify messages instead of pointing at them: the
source mailbox (`CMbox*` is long-lived, or its account and name) plus the
**UIDs** of the messages (or sequence numbers plus the mailbox's UIDVALIDITY
for mailboxes without UIDs). Each drop target resolves them with
`CMbox::GetMessageUID` when it uses them and skips the ones that no longer
exist. This changes the format of the internal drag data and every drop
target listed above.

Smaller alternative: keep the pointers, and have every drop target validate
each one with `mbox->GetMessageIndex(msg) != 0` (as the drag-as-text code
now does) before use, and again after any call that runs the event loop or
the network. Less change, but each drop target has to get it right, and a
freed address reused by a new message would pass the check.

### How to test

Under Valgrind (`tools/start-valgrind.sh`): start dragging a selection of messages, and while holding
the drag let a remote expunge of those messages be processed (wait for a
mail check / IDLE update), then drop on a mailbox or a draft.

---

## 4. Uninitialised bytes reach Xft text drawing

### What happens

A Valgrind run (2026-12-07, scrolling a large mailbox) reported about 45
"Conditional jump or move depends on uninitialised value(s)" and "Use of
uninitialised value of size 8" in Xft and FreeType, all called from:

- `JXFontManager::GetStringWidth` (`JXFontManager.cpp:1240`) →
  `XftTextExtentsUtf8` → `FcUtf8ToUcs4` / `XftCharIndex` / `XftGlyphExtents`,
- `JXGC::DrawString` (`JXGC.cpp:654`) → `XftDrawStringUtf8` →
  `XftGlyphRender`.

So some string that Mulberry measures or draws contains bytes that were
never written: either a buffer filled with fewer bytes than the length
passed with it, or a length larger than the text. Xft then uses those bytes
to pick glyphs: wrong characters or widths on screen, and, depending on the
garbage, reads into glyph tables with an invalid index.

(Other uninitialised-value reports of that run came from `cdstring`'s
`getline` and `operator>>`, which called `strlen` on a partly filled stack
buffer; that was fixed by the `strnlen` change in `cdstring::_append`.
`CSplitterView::GetTotalSize` during construction is the JX toolkit asking
for a size before it is set, and harmless.)

### Why it is not fixed yet

Memcheck without `--track-origins=yes` says where the uninitialised value is
used, not where it came from, and the callers above are generic drawing
functions used by every table, title and caption. The origin has to be found
first.

### Proposed next step

Run once with `tools/start-valgrind.sh --track-origins` (Valgrind's
`--track-origins=yes`, about twice as slow again), reproduce the
same scrolling, and read the "Uninitialised value was created by a heap
allocation / stack allocation" part of each report. That names the buffer
and the code that filled it; the fix is then local (a length computed from
the actual text, or a buffer zero-initialised or terminated). Likely
candidates to look at first: the mailbox table's cell drawing
(`CMailboxTable::DrawMessage` and the address/subject text it builds), and
`DrawClippedStringUTF8` / `FilterUTF8ForDisplay`
(`Linux/Sources/Application/General/CMulberryCommon.cpp`), which copy and
shorten strings before drawing.

## 5. Crash after a network loss: OpenSSL writing into freed memory

### What happens

Core of 2026-12-09 (after a "connection problem" alert): the main thread
crashed in `CTaskQueue::DoNextWork` on a queued task whose vtable pointer
was overwritten. Two live queued tasks (a status task and the
"Error::INET::OSErrLogon" alert) were partly overwritten by OpenSSL data:
an `ASN1_STRING` and names of root certificates ("emSign ECC Root CA -
G3", "GlobalSign nv-sa"), which OpenSSL loads into a context's
certificate store during a TLS handshake. OpenSSL objects of a connection
were freed while still in use (or freed twice), so their memory was given
both to OpenSSL and to Mulberry. The mail check thread was checking INBOX
at the time.

### Where (two races on one connection)

1. `CMboxProtocol::Forceoff()` (queued as `CServerForceoffTask` after a
   failed reconnection) closed the mailboxes and the connection cache
   without the protocol lock, while the mail check thread could be using
   them. **Fixed 2026-12-09:** `CMailControl::ForceoffWhenIdle()` forces
   off only when no command is in progress (`TryIdleLock()`) and the mail
   check thread is not running, holding the protocol lock; otherwise it is
   retried from `CMailControl::SpendTime()`.
2. `CTLSSocket::TLSStartConnection()`: the `SSL_connect` loop accepts that
   the socket is closed by another thread during `TCPYield()` ("Connection
   may have been closed during yield"). `TCPClose()` then frees `m_tls`
   and `m_ctx` (`SSL_free`, `SSL_CTX_free`) while `SSL_connect` may still
   use them (the check of `m_tls` after the yield leaves a window).
   **Fixed 2026-12-09:** each socket records the thread doing I/O on it
   (`CTCPSocket::StSocketIO` in connect, TLS handshake, read and write). A
   close or abort from another thread (`DeferCloseToIOThread()`, called by
   `TCPClose`, `TCPAbort`, `TCPCloseConnection` and `CTLSSocket::TCPClose`)
   only shuts the socket down (`shutdown()`, which makes the blocked call
   return) and sets the abort flag; the I/O thread closes the descriptor
   and frees the SSL objects when its operation ends. The error log shows
   "close left to the thread doing I/O" when this happens.
   Not covered: deleting the socket (or its protocol) from another thread
   during I/O; and `CMboxProtocol::Logoff()` calls `Forceoff()` without
   the protocol lock when the connection waits to reconnect (same kind of
   race as 1, at the protocol level).

### How to test (Valgrind, `tools/start-valgrind.sh`)

With the IMAP and error logs on, start Mulberry under Valgrind, cut the
network for about a minute (Wi-Fi off), trigger a mail check during the
outage, restore it; two or three times. Memcheck reports an invalid
write in OpenSSL with the stack of the thread that freed the memory: it
tells whether race 2 (or another path) is involved.
