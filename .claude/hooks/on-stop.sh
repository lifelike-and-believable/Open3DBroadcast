#!/usr/bin/env bash
# Claude Code Stop hook: a cloud session may not end its turn while
# scripts/check.sh fails. Registered in .claude/settings.json.
#
# Exit codes are Claude Code's: 0 lets the turn end, 2 sends stderr back to
# Claude and keeps it working. Any other code is read as a broken hook and
# lets the turn end, so a failing check must leave with 2.
#
# Cloud sessions only: they run on Ubuntu, where check.sh works, and nobody is
# watching them. On a developer's Windows machine the UE build and tests are
# the verification (AGENTS.md), and this hook does nothing.

[ "${CLAUDE_CODE_REMOTE:-}" = "true" ] || exit 0

cd "${CLAUDE_PROJECT_DIR:-$(dirname "${BASH_SOURCE[0]}")/../..}" || exit 2

STATE=_o3ds_build/check
LOG="$STATE/stop-hook.log"
TRIES="$STATE/stop-hook.tries"
PASSED="$STATE/stop-hook.passed"
mkdir -p "$STATE"

# The commit plus every uncommitted change. A turn that changed nothing since
# the last green run (a question, a status report) does not run the checks again.
tree="$(
	{
		git rev-parse HEAD
		git diff HEAD
		git ls-files --others --exclude-standard -z | xargs -0 -r sha256sum
	} 2>/dev/null | sha256sum
)"
[ "$(cat "$PASSED" 2>/dev/null)" = "$tree" ] && exit 0

if bash scripts/check.sh >"$LOG" 2>&1; then
	echo "$tree" >"$PASSED"
	rm -f "$TRIES"
	exit 0
fi

# A check that cannot pass must not keep the session running forever: after
# three failed runs in a row the turn ends, and the failure is shown instead.
tries=$(($(cat "$TRIES" 2>/dev/null || echo 0) + 1))
if [ "$tries" -ge 3 ]; then
	rm -f "$TRIES"
	echo '{"systemMessage": "scripts/check.sh still fails after three runs. The turn ended with failing checks; do not merge. Log: _o3ds_build/check/stop-hook.log"}'
	exit 0
fi
echo "$tries" >"$TRIES"

{
	echo "scripts/check.sh failed (run $tries of 3). Fix the cause, or say why it cannot be fixed in this session. Full log: $LOG"
	tail -n 60 "$LOG"
} >&2
echo "Checks failed"
exit 2
