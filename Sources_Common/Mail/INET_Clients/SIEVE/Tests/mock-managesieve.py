#!/usr/bin/env python3
#
#    Copyright (c) 2026 Mulberry contributors. All rights reserved.
#
#    Licensed under the Apache License, Version 2.0 (the "License");
#    you may not use this file except in compliance with the License.
#    You may obtain a copy of the License at
#
#        http://www.apache.org/licenses/LICENSE-2.0
#
#    Unless required by applicable law or agreed to in writing, software
#    distributed under the License is distributed on an "AS IS" BASIS,
#    WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
#    See the License for the specific language governing permissions and
#    limitations under the License.

"""A mock ManageSieve server (RFC 5804) for checking Mulberry's OAuth2 logon
(OAUTH2-PLAN.md, task 4.6): no real server offers ManageSieve with OAuth2 to
the test accounts.

It offers SASL XOAUTH2 and OAUTHBEARER, checks the form of the initial
response Mulberry sends (a string, the base64 of "user=...^Aauth=Bearer
...^A^A" or of the OAUTHBEARER GS2 form), and prints the user and the
length of the token, never the token.  The token itself is not checked: any
bearer token is accepted.

    mock-managesieve.py [--port 4190] [--challenge]

--challenge: the first AUTHENTICATE of each run gets the error challenge
(the base64 of a JSON status 401), as Google sends it; Mulberry must answer
it ("" for XOAUTH2, "AQ==" for OAUTHBEARER), get NO, then connect again with
a new token, which is accepted.

In Mulberry: a ManageSieve account on server localhost:4190, no TLS (this
mock has none: only for 127.0.0.1), method OAuth2, user an address whose
provider is configured (Automatic finds it by its domain).  Opening the
account's scripts runs the logon; LISTSCRIPTS answers one script.

Only the standard library; listens on 127.0.0.1 only.
"""

import argparse
import base64
import socketserver
import sys

SCRIPT = b'require "fileinto";\r\nkeep;\r\n'

CAPABILITIES = (
    b'"IMPLEMENTATION" "Mulberry mock ManageSieve"\r\n'
    b'"SASL" "XOAUTH2 OAUTHBEARER"\r\n'
    b'"SIEVE" "fileinto reject vacation"\r\n'
    b'"VERSION" "1.0"\r\n'
)

state = {"challenged": False}


def log(text):
    print(text, flush=True)


class Session(socketserver.StreamRequestHandler):
    def send(self, data):
        self.wfile.write(data)
        self.wfile.flush()

    def read_line(self):
        line = self.rfile.readline()
        if not line:
            raise EOFError()
        return line.rstrip(b"\r\n")

    # The strings of a command line: quoted strings, or literals
    # {n} / {n+} whose data follow the line
    def strings(self, rest):
        result = []
        while rest:
            rest = rest.lstrip(b" ")
            if not rest:
                break
            if rest.startswith(b'"'):
                end = 1
                value = bytearray()
                while end < len(rest) and rest[end:end + 1] != b'"':
                    if rest[end:end + 1] == b"\\":
                        end += 1
                    value += rest[end:end + 1]
                    end += 1
                result.append(bytes(value))
                rest = rest[end + 1:]
            elif rest.startswith(b"{"):
                close = rest.index(b"}")
                size = int(rest[1:close].rstrip(b"+"))
                if not rest[1:close].endswith(b"+"):
                    self.send(b'OK "go on"\r\n')
                result.append(self.rfile.read(size))
                rest = self.read_line()
            else:
                word, _, rest = rest.partition(b" ")
                result.append(word)
        return result

    def check_response(self, mechanism, data):
        try:
            decoded = base64.b64decode(data, validate=True)
        except Exception:
            return "the initial response is not base64"
        if mechanism == "XOAUTH2":
            fields = decoded.split(b"\x01")
            if len(fields) != 4 or fields[2:] != [b"", b""] or not fields[0].startswith(b"user=") or \
                    not fields[1].startswith(b"auth=Bearer "):
                return "not the XOAUTH2 form user=...^Aauth=Bearer ...^A^A"
            user = fields[0][5:]
            token = fields[1][12:]
        else:
            header, _, rest = decoded.partition(b"\x01")
            fields = rest.split(b"\x01")
            if not header.startswith(b"n,a=") or len(fields) < 2 or fields[-2:] != [b"", b""]:
                return "not the OAUTHBEARER form n,a=...,^A...auth=Bearer ...^A^A"
            user = header[4:].rstrip(b",")
            auth = [f for f in fields if f.startswith(b"auth=Bearer ")]
            if not auth:
                return "no auth=Bearer in the OAUTHBEARER response"
            token = auth[0][12:]
        log("  user %s, token of %d bytes" % (user.decode("utf-8", "replace"), len(token)))
        return None

    def authenticate(self, args):
        if not args:
            self.send(b'NO "AUTHENTICATE needs a mechanism"\r\n')
            return False
        mechanism = args[0].decode("ascii", "replace").upper()
        log("AUTHENTICATE %s (%s initial response)" % (mechanism, "with an" if len(args) > 1 else "without"))
        if mechanism not in ("XOAUTH2", "OAUTHBEARER"):
            self.send(b'NO "mechanism not offered"\r\n')
            return False
        if len(args) > 1:
            data = args[1]
        else:
            self.send(b'""\r\n')
            data = self.strings(self.read_line())[0]
        problem = self.check_response(mechanism, data)
        if problem:
            log("  refused: " + problem)
            self.send(('NO "%s"\r\n' % problem).encode())
            return False

        if args_challenge and not state["challenged"]:
            state["challenged"] = True
            challenge = base64.b64encode(b'{"status":"401","schemes":"bearer","scope":"https://mail.google.com/"}')
            self.send(b'"' + challenge + b'"\r\n')
            reply = self.strings(self.read_line())
            expected = b"" if mechanism == "XOAUTH2" else b"AQ=="
            log("  error challenge sent; the client answered %r (%s)" %
                (reply[0] if reply else None, "right" if reply and reply[0] == expected else "WRONG"))
            self.send(b'NO "invalid token (mock)"\r\n')
            return False

        self.send(b'OK "authenticated (mock)"\r\n')
        log("  accepted")
        return True

    def handle(self):
        log("--- connection from %s:%d" % self.client_address)
        self.send(CAPABILITIES + b'OK "Mulberry mock ManageSieve ready"\r\n')
        try:
            while True:
                line = self.read_line()
                command, _, rest = line.partition(b" ")
                verb = command.upper()
                if verb == b"AUTHENTICATE":
                    self.authenticate(self.strings(rest))
                    continue
                log(line.decode("utf-8", "replace"))
                if verb == b"CAPABILITY":
                    self.send(CAPABILITIES + b'OK "capability"\r\n')
                elif verb == b"LOGOUT":
                    self.send(b'OK "bye"\r\n')
                    return
                elif verb == b"LISTSCRIPTS":
                    self.send(b'"mock" ACTIVE\r\nOK "listscripts"\r\n')
                elif verb == b"GETSCRIPT":
                    self.send(b"{%d}\r\n" % len(SCRIPT) + SCRIPT + b'\r\nOK "getscript"\r\n')
                elif verb in (b"HAVESPACE", b"SETACTIVE", b"DELETESCRIPT", b"NOOP"):
                    self.send(b'OK "done"\r\n')
                elif verb == b"PUTSCRIPT":
                    self.strings(rest)
                    self.send(b'OK "stored (not really)"\r\n')
                else:
                    self.send(b'NO "unknown command (mock)"\r\n')
        except (EOFError, ConnectionError):
            pass
        log("--- connection closed")


class Server(socketserver.ThreadingTCPServer):
    allow_reuse_address = True
    daemon_threads = True


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Mock ManageSieve server for Mulberry's OAuth2 logon")
    parser.add_argument("--port", type=int, default=4190)
    parser.add_argument("--challenge", action="store_true",
                        help="answer the first AUTHENTICATE with an error challenge")
    options = parser.parse_args()
    args_challenge = options.challenge
    with Server(("127.0.0.1", options.port), Session) as server:
        log("mock ManageSieve on 127.0.0.1:%d%s" % (options.port, " (error challenge first)" if args_challenge else ""))
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass
    sys.exit(0)
