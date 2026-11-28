#!/bin/sh
#
# Tests of keyring-tool (OAUTH2-PLAN.md, task 2.3), in a temporary folder:
# create, keys (lengths only, never a value), refusals, version 1 not
# converted, permission warning.
#
# Usage: keyring-tool-tests.sh TOOL TEST
#   TOOL  the keyring-tool program
#   TEST  the keyring-test program (writes the sample keyrings)

TOOL=$1
TEST=$2
[ -x "$TOOL" ] && [ -x "$TEST" ] || { echo "usage: $0 TOOL TEST" >&2; exit 2; }
DIR=$(mktemp -d "${TMPDIR:-/tmp}/keyring-tool-tests.XXXXXX") || exit 1
trap 'rm -rf "$DIR"' EXIT

failed=0
check() {
	# check DESCRIPTION COMMAND...: the command must succeed
	description=$1
	shift
	if "$@" > /dev/null 2>&1; then
		echo "ok      $description"
	else
		echo "FAILED  $description"
		failed=$((failed + 1))
	fi
}

# run NAME INPUT ARGS...: the tool with INPUT on standard input; NAME.out,
# NAME.err and NAME.status in DIR
run() {
	name=$1
	input=$2
	shift 2
	printf '%s' "$input" | "$TOOL" "$@" > "$DIR/$name.out" 2> "$DIR/$name.err"
	echo $? > "$DIR/$name.status"
}
status() {
	[ "$(cat "$DIR/$1.status")" = "$2" ]
}

K=$DIR/new.keyring
run create 'Pass-1234
Pass-1234
' create "$K"
check "create: an empty keyring, mode 0600" sh -c "
	[ \"\$(cat '$DIR/create.status')\" = 0 ] && [ \"\$(ls -l '$K' | cut -c1-10)\" = '-rw-------' ] &&
	[ \"\$(head -c 20 '$K')\" = 'MULBERRY-KEYRING-V2' ]"
run keysempty 'Pass-1234
' keys "$K"
check "keys of the new keyring: version 2, mode 0600, 0 entries" sh -c "
	[ \"\$(cat '$DIR/keysempty.status')\" = 0 ] &&
	grep -q -x '$K: version 2, mode 0600, 0 entries' '$DIR/keysempty.out'"

cp -p "$K" "$DIR/before"
run exists 'Other-1234
Other-1234
' create "$K"
check "create on an existing file: refused, file unchanged" sh -c "
	[ \"\$(cat '$DIR/exists.status')\" = 1 ] && grep -q 'exists: not overwritten' '$DIR/exists.err' &&
	cmp -s '$K' '$DIR/before'"
run differ 'Pass-1234
Pass-12345
' create "$DIR/differ.keyring"
run empty '

' create "$DIR/empty.keyring"
check "create: different or empty passphrases refused, no file" sh -c "
	[ \"\$(cat '$DIR/differ.status')\" = 1 ] && grep -q 'the passphrases differ' '$DIR/differ.err' &&
	[ \"\$(cat '$DIR/empty.status')\" = 1 ] && grep -q 'the passphrase is empty' '$DIR/empty.err' &&
	[ ! -e '$DIR/differ.keyring' ] && [ ! -e '$DIR/empty.keyring' ]"
run wrong 'pass-1234
' keys "$K"
check "keys with a wrong passphrase: exit 1, said, file unchanged" sh -c "
	[ \"\$(cat '$DIR/wrong.status')\" = 1 ] && grep -q 'cannot be decrypted' '$DIR/wrong.err' &&
	cmp -s '$K' '$DIR/before'"

# The sample entries of keyring-test: lengths 20, 9 and 28 bytes
S=$DIR/sample.keyring
"$TEST" --write-sample "$S" Sample-1234
run sample 'Sample-1234
' keys "$S"
check "keys: each key with the length of its value" sh -c "
	[ \"\$(cat '$DIR/sample.status')\" = 0 ] &&
	grep -q -x '$S: version 2, mode 0600, 3 entries' '$DIR/sample.out' &&
	grep -q -x '  imaps:user@imap.example.org  (20 bytes)' '$DIR/sample.out' &&
	grep -q -x '  https://user@dav.example.org  (9 bytes)' '$DIR/sample.out' &&
	grep -q -x '  oauth2:google:user@example.org  (28 bytes)' '$DIR/sample.out'"
check "keys: no value in the output" sh -c "
	! grep -q -e 'p@ss' -e 'refresh_token' '$DIR/sample.out' '$DIR/sample.err'"

V1=$DIR/v1.keyring
"$TEST" --write-sample-v1 "$V1" Sample-1234
cp -p "$V1" "$DIR/v1.before"
run v1 'Sample-1234
' keys "$V1"
check "keys of a version 1 keyring: listed, not converted" sh -c "
	[ \"\$(cat '$DIR/v1.status')\" = 0 ] && grep -q ': version 1, mode' '$DIR/v1.out' &&
	grep -q -x '  imaps:user@imap.example.org  (20 bytes)' '$DIR/v1.out' &&
	cmp -s '$V1' '$DIR/v1.before' && [ ! -e '$V1.v1.bak' ]"

chmod 644 "$S"
run open 'Sample-1234
' keys "$S"
check "keys: mode 0644 reported" sh -c "
	grep -q 'warning: readable or writable by group or others (mode 0644)' '$DIR/open.out'"

run usage '' list "$K"
run noargs ''
check "usage: exit 2" sh -c "
	[ \"\$(cat '$DIR/usage.status')\" = 2 ] && [ \"\$(cat '$DIR/noargs.status')\" = 2 ]"
run missing 'x
' keys "$DIR/none.keyring"
check "keys of a missing file: exit 1" sh -c "
	[ \"\$(cat '$DIR/missing.status')\" = 1 ] && grep -q 'does not exist' '$DIR/missing.err'"

if [ $failed -ne 0 ]; then
	echo "keyring-tool-tests: $failed checks failed"
	exit 1
fi
echo "keyring-tool-tests: all checks passed"
