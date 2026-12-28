#!/bin/sh
#
# Tests of CSecretServiceStore and secret-service-tool (OAUTH2-PLAN.md, tasks
# 2.4a-c) against a real provider, gnome-keyring, on a private session bus with
# a throwaway home folder: the user's own keyrings and session bus are never
# used.  The bus has its own configuration with an empty service folder, so
# nothing is started on it except what this script starts.  Skipped when
# dbus-run-session or gnome-keyring-daemon is missing.
#
# Usage: secret-service-tests.sh TEST TOOL
#   TEST  the secret-service-test program
#   TOOL  the secret-service-tool program
# With SECRET_SERVICE_TESTS_KEEP set, the folder of the run is kept and named.

TEST=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
TOOL=$(cd "$(dirname "$2")" && pwd)/$(basename "$2")
[ -x "$TEST" ] && [ -x "$TOOL" ] || { echo "usage: $0 TEST TOOL" >&2; exit 2; }
for program in dbus-run-session gnome-keyring-daemon dbus-send; do
	if ! command -v $program > /dev/null 2>&1; then
		echo "secret-service-tests: skipped: $program not found"
		exit 0
	fi
done
HAVE_SECRET_TOOL=$(command -v secret-tool || true)

DIR=$(mktemp -d "${TMPDIR:-/tmp}/secret-service-tests.XXXXXX") || exit 1
mkdir -p "$DIR/home" "$DIR/run" "$DIR/services" "$DIR/out"
chmod 700 "$DIR/run"
KEYRINGS_BEFORE=$(pgrep gnome-keyring-daemon | sort)
cleanup() {
	# gnome-keyring daemons started here, if any outlived their bus
	for pid in $(pgrep gnome-keyring-daemon | sort); do
		echo "$KEYRINGS_BEFORE" | grep -q -x "$pid" || kill "$pid" 2>/dev/null
	done
	if [ -n "${SECRET_SERVICE_TESTS_KEEP:-}" ]; then
		echo "secret-service-tests: files kept in $DIR"
	else
		rm -rf "$DIR"
	fi
}
trap cleanup EXIT

cat > "$DIR/session.conf" <<EOF
<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN"
 "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig>
  <type>session</type>
  <listen>unix:tmpdir=$DIR</listen>
  <servicedir>$DIR/services</servicedir>
  <policy context="default">
    <allow send_destination="*" eavesdrop="true"/>
    <allow eavesdrop="true"/>
    <allow own="*"/>
  </policy>
</busconfig>
EOF

failed=0
check() {
	# check DESCRIPTION COMMAND...: the command must succeed
	description=$1
	shift
	if "$@" > "$DIR/out/last" 2>&1; then
		echo "ok      $description"
	else
		echo "FAILED  $description"
		sed 's/^/        /' "$DIR/out/last"
		failed=$((failed + 1))
	fi
}

# A clean environment: no DISPLAY (no X11 autolaunch of a bus), the
# throwaway home
CLEAN="env -i PATH=$PATH HOME=$DIR/home XDG_RUNTIME_DIR=$DIR/run"

check "keys and attributes (no bus)" "$TEST" keys
check "encrypted session: HKDF vector, key agreement, AES-CBC, refused input (no bus)" "$TEST" crypto
check "worker thread: pump while waiting, cancel, nested call refused, one call at a time, cancel and nested call while waiting for another call" "$TEST" threaded
check "no session bus: reported" $CLEAN DBUS_SESSION_BUS_ADDRESS=unix:path=$DIR/no-such-socket "$TEST" error "no session bus"
check "no provider on the bus: reported" $CLEAN dbus-run-session --config-file="$DIR/session.conf" -- \
	"$TEST" error "no Secret Service provider"

# On a bus with gnome-keyring, unlocked with a test password
cat > "$DIR/inside.sh" <<EOF
OUT=$DIR/out
printf 'test-pass' | gnome-keyring-daemon --unlock --components=secrets > "\$OUT/gk.env" 2> "\$OUT/gk.err"
sleep 1
"$TEST" store plain > "\$OUT/store-plain.out" 2>&1; echo \$? > "\$OUT/store-plain.status"
"$TEST" store encrypted previous > "\$OUT/store.out" 2>&1; echo \$? > "\$OUT/store.status"
"$TEST" store plain previous > "\$OUT/store-plain-after.out" 2>&1; echo \$? > "\$OUT/store-plain-after.status"
"$TEST" store encrypted previous > "\$OUT/store-after.out" 2>&1; echo \$? > "\$OUT/store-after.status"
if [ -n "$HAVE_SECRET_TOOL" ]; then
	secret-tool lookup application mulberry-test type oauth2-client-secret provider google \
		client_id 910-abc.apps.googleusercontent.com > "\$OUT/lookup.out" 2>&1
	secret-tool search --all application mulberry-test > "\$OUT/search.out" 2>&1
fi
printf 'tool-value-123\n' | "$TOOL" --application mulberry-test set oauth2:microsoft:bob@outlook.com > "\$OUT/tool-set.out" 2>&1
echo \$? > "\$OUT/tool-set.status"
"$TOOL" --application mulberry-test keys > "\$OUT/tool-keys.out" 2>&1; echo \$? > "\$OUT/tool-keys.status"
"$TOOL" --application mulberry-test remove oauth2:microsoft:bob@outlook.com > "\$OUT/tool-remove.out" 2>&1
"$TOOL" --application mulberry-test keys > "\$OUT/tool-keys2.out" 2>&1
"$TOOL" --application mulberry-test available > "\$OUT/tool-available.out" 2>&1; echo \$? > "\$OUT/tool-available.status"
"$TOOL" bogus > /dev/null 2>&1; echo \$? > "\$OUT/tool-usage.status"
# Lock the default collection, then read
collection=\$(dbus-send --session --print-reply --dest=org.freedesktop.secrets /org/freedesktop/secrets \
	org.freedesktop.Secret.Service.ReadAlias string:default | sed -n 's/.*object path "\(.*\)"/\1/p')
dbus-send --session --print-reply --dest=org.freedesktop.secrets /org/freedesktop/secrets \
	org.freedesktop.Secret.Service.Lock array:objpath:\$collection > "\$OUT/lock.out" 2>&1
"$TEST" locked > "\$OUT/locked.out" 2>&1; echo \$? > "\$OUT/locked.status"
EOF
$CLEAN dbus-run-session --config-file="$DIR/session.conf" -- sh "$DIR/inside.sh" > "$DIR/out/inside.log" 2>&1
O=$DIR/out

check "plain session (future fallback only): store, read, replace, list, remove, other application (gnome-keyring)" sh -c "
	cat '$O/store-plain.out'; [ \"\$(cat '$O/store-plain.status')\" = 0 ]"
check "encrypted session: the same, after reading what the plain session wrote" sh -c "
	cat '$O/store.out'; [ \"\$(cat '$O/store.status')\" = 0 ]"
check "plain session: reads what the encrypted session wrote" sh -c "
	cat '$O/store-plain-after.out'; [ \"\$(cat '$O/store-plain-after.status')\" = 0 ]"
check "encrypted session: reads that again (items left for secret-tool)" sh -c "
	cat '$O/store-after.out'; [ \"\$(cat '$O/store-after.status')\" = 0 ]"
if [ -n "$HAVE_SECRET_TOOL" ]; then
	check "secret-tool finds the item by its attributes" sh -c "
		[ \"\$(cat '$O/lookup.out')\" = 'GOCSPX-secret' ]"
	check "labels and attributes as seen by secret-tool" sh -c "
		grep -q -x 'label = mulberry-test: oauth2-client-secret – 910-abc.apps.googleusercontent.com' '$O/search.out' &&
		grep -q -x 'attribute.client_id = 910-abc.apps.googleusercontent.com' '$O/search.out' &&
		grep -q -x 'label = mulberry-test: password – imaps:jane@imap.example.org' '$O/search.out' &&
		grep -q -x 'attribute.account = imaps:jane@imap.example.org' '$O/search.out' &&
		grep -q -x 'label = mulberry-test: oauth2-refresh-token – jane@gmail.com' '$O/search.out' &&
		grep -q -x 'attribute.user = jane@gmail.com' '$O/search.out' &&
		[ \"\$(grep -c '^label = ' '$O/search.out')\" = 3 ]"
fi
check "tool: set, keys with lengths only, remove, available" sh -c "
	[ \"\$(cat '$O/tool-set.status')\" = 0 ] &&
	grep -q -x 'stored: mulberry-test: oauth2-refresh-token – bob@outlook.com' '$O/tool-set.out' &&
	[ \"\$(cat '$O/tool-keys.status')\" = 0 ] &&
	grep -q -x '4 items of application \"mulberry-test\"' '$O/tool-keys.out' &&
	grep -q -x '  oauth2:microsoft:bob@outlook.com  (14 bytes)' '$O/tool-keys.out' &&
	grep -q -x '  oauth2-client-secret:google:910-abc.apps.googleusercontent.com  (13 bytes)' '$O/tool-keys.out' &&
	! grep -q -e 'tool-value' -e 'GOCSPX' -e 'token-three' '$O/tool-keys.out' &&
	grep -q -x '3 items of application \"mulberry-test\"' '$O/tool-keys2.out' &&
	[ \"\$(cat '$O/tool-available.status')\" = 0 ] && [ \"\$(cat '$O/tool-usage.status')\" = 2 ] &&
	grep -q -x 'session: dh-ietf1024-sha256-aes128-cbc-pkcs7 (secrets encrypted on the bus)' '$O/tool-available.out'"
check "locked collection without prompter, and a stop requested: ended cleanly and in time" sh -c "
	cat '$O/locked.out'; [ \"\$(cat '$O/locked.status')\" = 0 ]"

# A fake provider: without encryption (plain fallback, or refused when
# encryption is required), and with an invalid public key
cat > "$DIR/fake.sh" <<EOF
OUT=$DIR/out
for kind in no-encryption bad-key; do
	rm -f "\$OUT/ready"
	"$TEST" fake-provider \$kind "\$OUT/ready" > "\$OUT/fake-\$kind.log" 2>&1 &
	pid=\$!
	tries=0
	while [ ! -s "\$OUT/ready" ] && [ \$tries -lt 50 ]; do
		sleep 0.1
		tries=\$((tries + 1))
	done
	"$TEST" fallback \$kind > "\$OUT/fallback-\$kind.out" 2>&1; echo \$? > "\$OUT/fallback-\$kind.status"
	kill \$pid 2>/dev/null
	wait \$pid 2>/dev/null
done
EOF
$CLEAN dbus-run-session --config-file="$DIR/session.conf" -- sh "$DIR/fake.sh" > "$DIR/out/fake.log" 2>&1
check "provider without encryption: refused (default); plain only with the future fallback mode" sh -c "
	cat '$O/fallback-no-encryption.out'; [ \"\$(cat '$O/fallback-no-encryption.status')\" = 0 ]"
check "provider with an invalid public key: no session, no fallback to plain" sh -c "
	cat '$O/fallback-bad-key.out'; [ \"\$(cat '$O/fallback-bad-key.status')\" = 0 ]"

if [ $failed -ne 0 ]; then
	echo "secret-service-tests: $failed checks failed (bus log:)"
	sed 's/^/        /' "$O/inside.log" | tail -20
	exit 1
fi
echo "secret-service-tests: all checks passed"
