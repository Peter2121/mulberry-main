#!/bin/sh
# Start the Mulberry built in this repository (Linux/mulberry: built with -g,
# not stripped; NOT the installed, stripped one) under Valgrind's memcheck,
# to catch reads and writes outside allocated memory and use of freed memory.
#
# Usage: tools/start-valgrind.sh [--track-origins] [mulberry arguments...]
#   --track-origins   also report where uninitialised values come from
#                     (about twice as slow again; see PROBLEMS.md, item 4)
#
# Reports go to $VALGRIND_LOG_DIR/valgrind.<pid>.log
# (default ~/.mulberry/Logs).  Mulberry keeps running after an error.

repo=$(cd "$(dirname "$0")/.." && pwd)
bin="$repo/Linux/mulberry"
logdir="${VALGRIND_LOG_DIR:-$HOME/.mulberry/Logs}"

origins="--track-origins=no"
if [ "$1" = "--track-origins" ]; then
	origins="--track-origins=yes"
	shift
fi

if [ ! -x "$bin" ]; then
	echo "No Mulberry binary at $bin; build it first (gmake -C Linux mulberry)." >&2
	exit 1
fi

# Both use ~/.mulberry: refuse to run next to another Mulberry, plain or
# under Valgrind (whose process is named memcheck-<arch>-freebsd)
if pgrep -x mulberry >/dev/null || pgrep -f '^[^ ]*memcheck[^ ]* .*/mulberry( |$)' >/dev/null; then
	echo "Another Mulberry is running; quit it first." >&2
	exit 1
fi

mkdir -p "$logdir" || exit 1

echo "Starting Mulberry under Valgrind (about 20-50x slower)"
echo "Binary: $bin"
echo "Report: $logdir/valgrind.<pid>.log"

# --freelist-vol / --freelist-big-blocks  keep freed memory unusable longer (1 GB)
# --leak-check=no                          leaks are not what we look for
# --show-mismatched-frees=no               old code frees malloc()ed blocks with
#                                         delete[]: hundreds of reports at start
# --num-callers=40                         deep stacks for the table code
# --child-silent-after-fork=yes            no reports from a launched browser
cd "$repo/Linux" || exit 1
valgrind --tool=memcheck \
	--log-file="$logdir/valgrind.%p.log" \
	--freelist-vol=1000000000 --freelist-big-blocks=10000000 \
	--leak-check=no $origins --show-mismatched-frees=no \
	--num-callers=40 --error-limit=no \
	--child-silent-after-fork=yes \
	"$bin" "$@"
status=$?

echo "Mulberry exited with status $status"
ls -l "$logdir"/valgrind.*.log 2>/dev/null
exit $status
