#!/usr/bin/env bash
# Fails if a vendored FFI binary contains ffmpeg or OpenH264.
#
# Neither is reachable from this plugin - the livekit_ffi C ABI has no video
# path at all - but both are copyleft/patent-encumbered and we ship the bytes,
# which is what creates the obligation. See docs/webrtc-codec-removal-plan.md.
#
# CI: .github/workflows/open3dbroadcast-fab-package.yml runs this on every
# binary in the Fab source package, and again with no arguments on the main
# plugin tree; .github/workflows/open3dbroadcast-plugin-ci.yml runs it with
# --addon on the Open3DBroadcastWebRTC add-on. All three are required gates
# (CI-8, ADR 0002). The add-on passes since livekit_ffi v0.4.0, which is built
# against an H.264-free libwebrtc (WR-0).
#
# Usage: Build/Scripts/check-no-video-codecs.sh [--addon | binary ...]
#        (no arguments: every vendored FFI binary in the Open3DBroadcast
#        plugin; --addon: every one in the Open3DBroadcastWebRTC add-on)

set -uo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
PLUGIN="$REPO_ROOT/ProjectSandbox/Plugins/Open3DBroadcast"
if [ "${1:-}" = "--addon" ]; then
	PLUGIN="$REPO_ROOT/ProjectSandbox/Plugins/Open3DBroadcastWebRTC"
	shift
fi

# Substrings that indicate ffmpeg or OpenH264 code is linked in. Deliberately
# not VP8/VP9/AV1: libvpx, dav1d and libaom are permissively licensed and are
# not what we are trying to remove.
PATTERNS=(avcodec avutil avformat swscale swresample openh264 WelsEnc WelsDec)

if [ "$#" -gt 0 ]; then
	BINARIES=("$@")
else
	BINARIES=()
	while IFS= read -r f; do BINARIES+=("$f"); done < <(
		find "$PLUGIN" -type f \( -name '*.dll' -o -name '*.so' -o -name '*.dylib' \) 2>/dev/null | sort
	)
fi

if [ "${#BINARIES[@]}" -eq 0 ]; then
	echo "No binaries found to scan under $PLUGIN" >&2
	exit 1
fi

if ! command -v strings >/dev/null 2>&1; then
	echo "ERROR: 'strings' not found (install binutils)" >&2
	exit 1
fi

status=0
for bin in "${BINARIES[@]}"; do
	if [ ! -f "$bin" ]; then
		echo "ERROR: not found: $bin" >&2
		status=1
		continue
	fi

	# MSVC mangles a pointer or reference to a class as [PQAR]E[AB]V<name>, so
	# webrtc's own "PEAVCodecLookupHelper" would read as "avcodec". Break that
	# prefix before matching; ffmpeg's AVCodec is a struct (prefix ...AU).
	text=$(strings -a "$bin" | sed -E 's/([PQAR]E[AB])V(Codec)/\1_\2/g')
	hits=""
	for pat in "${PATTERNS[@]}"; do
		n=$(grep -ic -- "$pat" <<<"$text" || true)
		[ "$n" -gt 0 ] && hits+="    $pat: $n
"
	done

	rel="${bin#"$REPO_ROOT"/}"
	if [ -n "$hits" ]; then
		echo "FAIL  $rel"
		printf '%s' "$hits"
		status=1
	else
		echo "ok    $rel"
	fi
done

echo
if [ "$status" -ne 0 ]; then
	echo "Video codec code found in a shipped binary."
	echo "See docs/webrtc-codec-removal-plan.md: rebuild the binary against a"
	echo "libwebrtc with H.264 disabled rather than relaxing this scan."
else
	echo "No ffmpeg/OpenH264 found in any scanned binary."
fi
exit "$status"
