#!/usr/bin/env bash
# Runs the pull request checks that need neither Windows nor Unreal Engine, with
# the commands the CI jobs use, and exits non-zero if any of them failed.
#
# Covered: the source scans and the Fab source zip of
# .github/workflows/open3dbroadcast-plugin-ci.yml and
# open3dbroadcast-fab-package.yml, and the "Build & test (Linux, ASan/UBSan)"
# and "Plugin core mirror in sync" jobs of core-tests.yml.
#
# Left to CI: the fuzz runs and the warning ratchet (minutes each), the MSVC
# build, and the UE build and automation tests (Windows runner). A green run
# here does not show that a plugin change builds.
#
# The Stop hook .claude/hooks/on-stop.sh runs this in Claude Code cloud
# sessions before a turn may end. Keep the two workflows and this file in step:
# a check added to one of those jobs belongs here too.
#
# Needs python3, cmake, ninja and a C++ compiler. Fetches the flatbuffers,
# crccpp and nng submodules when they are missing. Build output goes to
# _o3ds_build/ (ignored by git); the first run builds the three libraries and
# takes a few minutes, later runs rebuild only what changed.
#
# Usage: scripts/check.sh

set -uo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="$REPO_ROOT/_o3ds_build/check"
PREFIX="$OUT/usr"
CORE="$OUT/core"
SCRIPTS="$REPO_ROOT/Build/Scripts"
FAILED=()

cd "$REPO_ROOT" || exit 1
mkdir -p "$OUT"

# Runs one check and records its name if it fails. Every check runs, so one
# report lists everything that is wrong.
check() {
	local name="$1"
	shift
	echo
	echo "== $name"
	if ! "$@"; then
		FAILED+=("$name")
		return 1
	fi
}

fab_zip() {
	rm -rf "$OUT/fab"
	python3 "$SCRIPTS/fab-package.py" --self-test &&
		python3 "$SCRIPTS/fab-package.py" --out-dir "$OUT/fab" --engine-version 5.7 \
			--zip-name Open3DBroadcast-Fab-Source-check.zip
}

packaged_binaries_codecs() {
	local bins=()
	mapfile -t bins < "$OUT/fab/binaries.txt" || return 1
	if [ "${#bins[@]}" -eq 0 ]; then
		echo "The package contains no .dll/.so/.dylib; nothing to scan."
		return 0
	fi
	"$SCRIPTS/check-no-video-codecs.sh" "${bins[@]}"
}

submodules() {
	git submodule update --init thirdparty/flatbuffers thirdparty/crccpp thirdparty/nng
}

# Same options as core-tests.yml. The build trees are kept outside the
# submodule folders so the submodules stay clean.
build_dependency() {
	local name="$1"
	shift
	cmake -S "thirdparty/$name" -B "$OUT/deps/$name" -G Ninja \
		-DCMAKE_INSTALL_PREFIX="$PREFIX" "$@" >"$OUT/deps-$name.log" 2>&1 &&
		cmake --build "$OUT/deps/$name" >>"$OUT/deps-$name.log" 2>&1 &&
		cmake --install "$OUT/deps/$name" >>"$OUT/deps-$name.log" 2>&1 &&
		git -C "thirdparty/$name" rev-parse HEAD >"$OUT/deps/$name.built"
}

# Rebuilds a library only when its submodule pin moved since the last build.
dependency() {
	local name="$1"
	if [ "$(cat "$OUT/deps/$name.built" 2>/dev/null)" = "$(git -C "thirdparty/$name" rev-parse HEAD)" ]; then
		return 0
	fi
	echo "Building thirdparty/$name (log: $OUT/deps-$name.log)"
	build_dependency "$@" || {
		tail -n 40 "$OUT/deps-$name.log"
		return 1
	}
}

dependencies() {
	mkdir -p "$OUT/deps"
	dependency nng -DCMAKE_BUILD_TYPE=Release -DNNG_TESTS=OFF -DNNG_ENABLE_TLS=OFF &&
		dependency crccpp &&
		dependency flatbuffers -DCMAKE_BUILD_TYPE=Release -DFLATBUFFERS_BUILD_TESTS=OFF
}

core_build() {
	cmake -S . -B "$CORE" -G Ninja \
		-DCMAKE_BUILD_TYPE=Debug \
		-DCMAKE_PREFIX_PATH="$PREFIX" \
		-DO3DS_DISABLE_WEBRTC=ON \
		-DO3DS_BUILD_TESTS=ON \
		-DO3DS_ENABLE_SANITIZERS=ON >"$OUT/core-configure.log" 2>&1 || {
		tail -n 40 "$OUT/core-configure.log"
		return 1
	}
	cmake --build "$CORE"
}

generated_header() {
	local schema="$1" header="$2"
	if ! diff -q "$CORE/src/_generated/$header" "src/$header"; then
		echo "src/$header differs from what flatc (thirdparty/flatbuffers pin) generates from src/$schema." >&2
		echo "Regenerate it with flatc --cpp -o src src/$schema, then run python3 Build/Scripts/sync_o3ds_core.py." >&2
		return 1
	fi
}

core_tests() {
	(cd "$CORE" && ctest -LE fuzz --output-on-failure)
}

check "Copyright headers" python3 "$SCRIPTS/check-copyright-headers.py"
check "Runtime modules free of editor code (self-test)" python3 "$SCRIPTS/check-runtime-editor-deps.py" --self-test
check "Runtime modules free of editor code" python3 "$SCRIPTS/check-runtime-editor-deps.py"
check "Transports use their runtime context (self-test)" python3 "$SCRIPTS/check-transport-metrics.py" --self-test
check "Transports use their runtime context" python3 "$SCRIPTS/check-transport-metrics.py"
check "Third-party binaries match their READMEs (self-test)" python3 "$SCRIPTS/check-third-party-binaries.py" --self-test
check "Third-party binaries match their READMEs" python3 "$SCRIPTS/check-third-party-binaries.py"
check "Release version script (self-test)" python3 "$SCRIPTS/release-version.py" --self-test
check "Markdown links resolve (self-test)" python3 "$SCRIPTS/check-markdown-links.py" --self-test
check "Markdown links resolve" python3 "$SCRIPTS/check-markdown-links.py"
if check "Fab source zip" fab_zip; then
	check "Video codec gate on the packaged binaries" packaged_binaries_codecs
fi
check "Video codec gate on the plugin tree" "$SCRIPTS/check-no-video-codecs.sh"

if check "Submodules (flatbuffers, crccpp, nng)" submodules; then
	check "Plugin core mirror in sync" python3 "$SCRIPTS/sync_o3ds_core.py" --check
	if check "Core dependencies" dependencies && check "Core library build" core_build; then
		check "src/o3ds_generated.h matches src/o3ds.fbs" generated_header o3ds.fbs o3ds_generated.h
		check "src/o3ds_control_generated.h matches src/o3ds_control.fbs" generated_header o3ds_control.fbs o3ds_control_generated.h
		check "Core tests (ctest, ASan/UBSan)" core_tests
	fi
fi

echo
if [ "${#FAILED[@]}" -gt 0 ]; then
	echo "FAILED (${#FAILED[@]}):"
	printf '  - %s\n' "${FAILED[@]}"
	exit 1
fi
echo "All checks passed."
