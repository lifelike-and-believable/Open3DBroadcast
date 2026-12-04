#!/usr/bin/env python3
"""Build the Fab source-only zip of the Open3DBroadcast plugin and check it.

The package is made from the files git tracks under the plugin folder, so
nothing that is gitignored or generated (Binaries/, Intermediate/) can reach
it. The o3ds core is part of that tree: the Open3DStreamCore module compiles
the mirror in Source/ThirdParty/Open3DStreamCore (WP-F1, ADR 0003). Then:

WebRTC (Open3DTransportWebRTC) ships in the package (ADR 0018, WP-F12). When the
staged .uplugin lists it, two of ADR 0018's Fab gates are checked here: G-W1,
check-no-video-codecs.sh passes on the staged livekit_ffi.dll; and G-W2, the
licence index lists livekit_ffi.dll and its .lib (as it must every shipped
binary) and livekit_ffi's licence and generated notices (LIVEKIT_NOTICES) are in
the package. Its gates G-W3 (counsel) and G-W4 (Fab rules) are answers from
people, recorded in docs/fab/requirements.md and checked at the WP-F10 dry run,
not here.

1. Modules listed in Build/Fab/exclude-modules.txt are removed: their
   Source/<Module>/ folder is dropped and their entry is removed from the
   staged .uplugin. The .uplugin edit is textual, so the rest of the file
   keeps its formatting (ADR 0002 asks for this; ConvertTo-Json rewrites it).
2. Files matching Build/Fab/exclude-files.txt are dropped.
3. The staged .uplugin gets "EngineVersion": "<X.Y>.0" from --engine-version
   (ADR 0014): the source descriptors carry none, and each Fab zip is for one
   engine. The edit is textual too, and the check below confirms the value.
4. The repository's CHANGELOG.md (the one changelog, ADR 0009 items 5 and 10)
   is copied into the staged plugin root. Config/FilterPlugin.ini lists it so
   RunUAT BuildPlugin keeps it as well.
5. The zip is written with a single top-level folder named after the plugin
   and fixed timestamps, so the same input gives the same bytes.
6. The zip is opened again and checked (see check_package), including that
   THIRD_PARTY_LICENSES.md lists every shipped prebuilt binary and no other
   (ADR 0002 section 5; see check_licence_index). The tracked
   tree is also checked before any exclusion (see check_tree), so a
   committed .pdb, a Python script, or a developer note under Source/
   fails even where a rule would leave it out of the zip.
   Any problem fails the script with exit code 1.

Outputs in --out-dir:
  <zip-name>              the package
  <zip-name>.manifest.txt one line per file: sha256, size, path
  stage/<Plugin>/         the staged tree the zip was made from
  binaries.txt            staged .dll/.so/.dylib paths, for
                          check-no-video-codecs.sh

--self-test runs the package checks on small synthetic zips; it needs no git
checkout and no --out-dir.

Python 3.8 or later, standard library only. Exit codes: 0 package written
and checked; 1 a check failed; 2 bad input (missing file, not a git
checkout, unreadable .uplugin).
"""

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
DEFAULT_PLUGIN_DIR = os.path.join(REPO_ROOT, "ProjectSandbox", "Plugins", "Open3DBroadcast")
DEFAULT_EXCLUDE_MODULES = os.path.join(REPO_ROOT, "Build", "Fab", "exclude-modules.txt")
DEFAULT_EXCLUDE_FILES = os.path.join(REPO_ROOT, "Build", "Fab", "exclude-files.txt")
DEFAULT_CHANGELOG = os.path.join(REPO_ROOT, "CHANGELOG.md")
CHANGELOG_NAME = "CHANGELOG.md"
LICENCE_INDEX = "THIRD_PARTY_LICENSES.md"

# Fixed zip timestamp (the earliest the zip format can store).
ZIP_DATE_TIME = (1980, 1, 1, 0, 0, 0)

# Checked on the finished zip regardless of exclude-files.txt.
FORBIDDEN_FILE_GLOBS = ["**/*.pdb", "**/*.py", "**/*.pyc"]
# Checked on every git-tracked file under the plugin, before any exclusion, so
# neither exclude-files.txt nor an excluded module can hide one (FAB-4, WP-F3).
# Debug symbols belong in a release asset, not the tree (Build/README.md).
FORBIDDEN_TREE_GLOBS = ["**/*.pdb"]
# Also checked on the whole tracked tree (HYG-1, WP-F6): scripts and test
# helpers such as a mock server live in docs/dev/, not in the plugin.
FORBIDDEN_TREE_SCRIPT_GLOBS = ["**/*.py", "**/*.pyc"]
# Markdown allowed under Source/ outside a ThirdParty/ folder: a module's
# user-facing README.md or USER_GUIDE.md. Planning, review and analysis notes
# go to docs/dev/<Module>/ (HYG-1, WP-F6).
ALLOWED_SOURCE_MARKDOWN = {"README.md", "USER_GUIDE.md"}
FORBIDDEN_TOP_DIRS = ["Binaries", "Intermediate", "Saved", "DerivedDataCache"]
# Markdown allowed in the package: end-user docs at the plugin root and
# anything under a ThirdParty/ folder (licences and notices).
ALLOWED_ROOT_MARKDOWN = {"README.md", "USER_GUIDE.md", "THIRD_PARTY_LICENSES.md", "Transport_Module_Comparison.md",
                         "CHANGELOG.md"}
REQUIRED_FILES = [
    "Resources/Icon128.png",
    # The o3ds core compiled from source (WP-F1, ADR 0003) and the FilterPlugin.ini that
    # tells BuildPlugin to package the root documents (FAB-2).
    "Source/ThirdParty/Open3DStreamCore/SYNC_STAMP.txt",
    "Config/FilterPlugin.ini",
    # The changelog is copied in from the repository root (ADR 0009 item 5); the licence index
    # is checked against the shipped binaries (ADR 0002 section 5).
    CHANGELOG_NAME,
    LICENCE_INDEX,
]
# Top-level folders BuildPlugin packages without a FilterPlugin.ini entry. Anything
# else at the top level must match a Config/FilterPlugin.ini rule, or BuildPlugin
# leaves it out of the package it compiles (FAB-2).
STANDARD_TOP_DIRS = {"Binaries", "Config", "Content", "Resources", "Shaders", "Source"}
FILTER_PLUGIN_INI = "Config/FilterPlugin.ini"
# Prebuilt core libraries that WP-F1 replaced with the Open3DStreamCore module.
FORBIDDEN_NAME_SUBSTRINGS = ["open3dstreamstatic", "flatbuffers.lib"]
# WebRTC in the package (ADR 0018 gates G-W1 and G-W2). Paths are relative to the plugin root.
WEBRTC_MODULE = "Open3DTransportWebRTC"
LIVEKIT_DIR = f"Source/{WEBRTC_MODULE}/ThirdParty/livekit_ffi/"
LIVEKIT_BINARIES = [LIVEKIT_DIR + "bin/Win64/livekit_ffi.dll", LIVEKIT_DIR + "lib/Win64/livekit_ffi.dll.lib"]
# The wrapper's MIT licence, the notice index, libwebrtc's LICENSE.md (from the pinned libwebrtc
# build) and the Rust crates' licences (cargo about); all four come from the livekit-ffi release zip.
LIVEKIT_NOTICES = ["LICENSE", "NOTICE.md", "THIRD_PARTY_LICENSES_LIBWEBRTC.md", "THIRD_PARTY_LICENSES_RUST.md",
                   "PATENTS_LIBWEBRTC.txt", "PATENTS_LIBVPX.txt", "PATENTS_LIBAOM.txt"]
CODEC_SCAN = os.path.join(REPO_ROOT, "Build", "Scripts", "check-no-video-codecs.sh")
BINARY_SUFFIXES = (".dll", ".so", ".dylib")
# Prebuilt binaries THIRD_PARTY_LICENSES.md must list: import and static libraries too.
LICENCE_BINARY_SUFFIXES = (".dll", ".lib", ".so", ".dylib", ".a")


class InputError(Exception):
    pass


def glob_to_regex(pattern):
    """Translate a glob to a regex. '*' stays in one segment, '**' spans segments."""
    out = []
    i = 0
    while i < len(pattern):
        c = pattern[i]
        if pattern.startswith("**/", i):
            out.append("(?:.*/)?")
            i += 3
        elif pattern.startswith("**", i):
            out.append(".*")
            i += 2
        elif c == "*":
            out.append("[^/]*")
            i += 1
        elif c == "?":
            out.append("[^/]")
            i += 1
        else:
            out.append(re.escape(c))
            i += 1
    return re.compile("^" + "".join(out) + "$", re.IGNORECASE)


def read_list(path):
    if not os.path.isfile(path):
        raise InputError(f"list file not found: {path}")
    items = []
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.split("#", 1)[0].strip()
            if line:
                items.append(line)
    return items


def git_tracked_files(plugin_dir):
    """Paths (relative to plugin_dir, forward slashes) that git tracks."""
    try:
        top = subprocess.run(["git", "-C", plugin_dir, "rev-parse", "--show-toplevel"],
                             check=True, capture_output=True, text=True).stdout.strip()
        out = subprocess.run(["git", "-C", top, "ls-files", "-z", "--", os.path.relpath(plugin_dir, top)],
                             check=True, capture_output=True).stdout
    except (OSError, subprocess.CalledProcessError) as e:
        raise InputError(f"cannot list git-tracked files under {plugin_dir}: {e}")
    prefix = os.path.relpath(plugin_dir, top).replace(os.sep, "/").rstrip("/") + "/"
    files = []
    for raw in out.split(b"\0"):
        if not raw:
            continue
        p = raw.decode("utf-8")
        if not p.startswith(prefix):
            continue
        rel = p[len(prefix):]
        if os.path.isfile(os.path.join(top, p)):  # skip files deleted in the working tree
            files.append(rel)
    if not files:
        raise InputError(f"git tracks no files under {plugin_dir}")
    return sorted(files)


def _skip_ws(text, i):
    while i < len(text) and text[i] in " \t\r\n":
        i += 1
    return i


def _scan_value_end(text, i):
    """Index just past the JSON value starting at text[i] (object, array, string or scalar)."""
    if text[i] == '"':
        i += 1
        while text[i] != '"':
            i += 2 if text[i] == "\\" else 1
        return i + 1
    if text[i] in "{[":
        depth = 0
        in_str = False
        while True:
            c = text[i]
            if in_str:
                if c == "\\":
                    i += 1
                elif c == '"':
                    in_str = False
            elif c == '"':
                in_str = True
            elif c in "{[":
                depth += 1
            elif c in "}]":
                depth -= 1
                if depth == 0:
                    return i + 1
            i += 1
    while i < len(text) and text[i] not in ",}] \t\r\n":
        i += 1
    return i


def parse_engine_version(value):
    """'5.8' or '5.8.2' -> '5.8.0', the form Fab expects in a descriptor."""
    m = re.match(r"^(\d+)\.(\d+)(?:\.\d+)?$", (value or "").strip())
    if not m:
        raise InputError(f"--engine-version must look like 5.8 or 5.8.0, not '{value}'")
    return f"{m.group(1)}.{m.group(2)}.0"


def stamp_engine_version(text, version):
    """Set "EngineVersion" in a .uplugin text, keeping all other text as is."""
    data = json.loads(text)
    if "EngineVersion" in data:
        result, n = re.subn(r'("EngineVersion"\s*:\s*)"[^"]*"', lambda m: m.group(1) + json.dumps(version), text, count=1)
    else:
        # Insert after "FileVersion", reusing the whitespace that follows it (newline and indent).
        result, n = re.subn(r'("FileVersion"\s*:\s*\d+\s*,)(\s*)',
                            lambda m: m.group(1) + m.group(2) + '"EngineVersion": ' + json.dumps(version) + "," + m.group(2),
                            text, count=1)
    expected = dict(data)
    expected["EngineVersion"] = version
    if n != 1 or json.loads(result) != expected:
        raise InputError(".uplugin: could not set EngineVersion (expected a top-level \"FileVersion\": N, entry)")
    return result


def remove_modules_from_uplugin(text, names):
    """Remove Modules[] entries whose Name is in names, keeping all other text as is."""
    data = json.loads(text)
    wanted = [m for m in data.get("Modules", []) if m.get("Name") not in names]
    if len(wanted) == len(data.get("Modules", [])):
        return text

    # Find the top-level "Modules" array.
    i = _skip_ws(text, 0)
    if text[i] != "{":
        raise InputError(".uplugin does not start with an object")
    i += 1
    arr_open = None
    while True:
        i = _skip_ws(text, i)
        if text[i] == "}":
            break
        key_end = _scan_value_end(text, i)
        key = json.loads(text[i:key_end])
        i = _skip_ws(text, key_end)
        assert text[i] == ":"
        i = _skip_ws(text, i + 1)
        if key == "Modules":
            arr_open = i
            break
        i = _skip_ws(text, _scan_value_end(text, i))
        if text[i] == ",":
            i += 1
    if arr_open is None or text[arr_open] != "[":
        raise InputError(".uplugin has no Modules array")

    arr_close = _scan_value_end(text, arr_open) - 1
    spans = []
    i = _skip_ws(text, arr_open + 1)
    while i < arr_close:
        end = _scan_value_end(text, i)
        spans.append((i, end))
        i = _skip_ws(text, end)
        if text[i] == ",":
            i = _skip_ws(text, i + 1)

    keep = [s for s in spans if json.loads(text[s[0]:s[1]]).get("Name") not in names]
    sep = text[spans[0][1]:spans[1][0]] if len(spans) > 1 else ",\n"
    body = sep.join(text[s:e] for s, e in keep)
    lead = text[arr_open + 1:spans[0][0]] if spans else ""
    tail = text[spans[-1][1]:arr_close] if spans else ""
    if not keep:
        lead = ""
    result = text[:arr_open + 1] + lead + body + tail + text[arr_close:]

    check = json.loads(result)
    expected = dict(data)
    expected["Modules"] = wanted
    if check != expected:
        raise InputError("internal error: .uplugin edit changed more than the Modules entries")
    return result


def stage(plugin_dir, stage_root, excluded_modules, exclude_globs, engine_version, changelog_path):
    plugin_name = None
    for f in os.listdir(plugin_dir):
        if f.endswith(".uplugin"):
            plugin_name = f[:-len(".uplugin")]
    if not plugin_name:
        raise InputError(f"no .uplugin in {plugin_dir}")

    files = git_tracked_files(plugin_dir)
    tree_errors = check_tree(files)
    present_modules = {p.split("/")[1] for p in files if p.startswith("Source/") and p.count("/") >= 2}
    report = {"removed_modules": [], "absent_modules": [], "excluded_files": [],
              "tree_errors": tree_errors}
    for m in excluded_modules:
        (report["removed_modules"] if m in present_modules else report["absent_modules"]).append(m)

    patterns = [glob_to_regex(g) for g in exclude_globs]
    kept = []
    for rel in files:
        parts = rel.split("/")
        if len(parts) > 2 and parts[0] == "Source" and parts[1] in excluded_modules:
            continue
        if any(p.match(rel) for p in patterns):
            report["excluded_files"].append(rel)
            continue
        kept.append(rel)

    dest = os.path.join(stage_root, plugin_name)
    if os.path.exists(dest):
        shutil.rmtree(dest)
    for rel in kept:
        src = os.path.join(plugin_dir, rel)
        dst = os.path.join(dest, rel)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copyfile(src, dst)

    # The repository root holds the only changelog; the plugin folder has none of its own.
    if not os.path.isfile(changelog_path):
        raise InputError(f"changelog not found: {changelog_path}")
    shutil.copyfile(changelog_path, os.path.join(dest, CHANGELOG_NAME))
    if CHANGELOG_NAME not in kept:
        kept.append(CHANGELOG_NAME)

    uplugin_rel = plugin_name + ".uplugin"
    with open(os.path.join(plugin_dir, uplugin_rel), encoding="utf-8-sig", newline="") as f:
        text = f.read()
    try:
        edited = stamp_engine_version(remove_modules_from_uplugin(text, set(excluded_modules)), engine_version)
    except json.JSONDecodeError as e:
        raise InputError(f"{uplugin_rel} is not valid JSON: {e}")
    with open(os.path.join(dest, uplugin_rel), "w", encoding="utf-8", newline="") as f:
        f.write(edited)
    return plugin_name, dest, sorted(kept), report


def write_zip(stage_dir, plugin_name, files, zip_path):
    with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for rel in files:
            info = zipfile.ZipInfo(f"{plugin_name}/{rel}", date_time=ZIP_DATE_TIME)
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = 0o644 << 16
            with open(os.path.join(stage_dir, rel), "rb") as f:
                z.writestr(info, f.read())


def check_tree(files):
    """Return problems in the tracked plugin tree itself, before any exclusion.

    A file reported here fails the job even when an exclude-files.txt rule or
    an excluded module would keep it out of the zip: it must not be committed
    under the plugin at all.
    - FORBIDDEN_TREE_GLOBS: debug symbols (FAB-4).
    - FORBIDDEN_TREE_SCRIPT_GLOBS: Python scripts (HYG-1).
    - Markdown under Source/, outside a ThirdParty/ folder, whose name is not
      in ALLOWED_SOURCE_MARKDOWN: developer notes (HYG-1).
    """
    errors = []
    forbidden = [glob_to_regex(g) for g in FORBIDDEN_TREE_GLOBS]
    bad = [rel for rel in files if any(p.match(rel) for p in forbidden)]
    if bad:
        errors.append("debug symbols are tracked in the plugin tree; remove them and publish them as a "
                      f"release asset instead (Build/README.md, \"Debug symbols\"): {bad}")

    scripts = [glob_to_regex(g) for g in FORBIDDEN_TREE_SCRIPT_GLOBS]
    bad = [rel for rel in files if any(p.match(rel) for p in scripts)]
    if bad:
        errors.append("scripts are tracked in the plugin tree; move them to docs/dev/<Module>/ "
                      f"(HYG-1): {bad}")

    bad = [rel for rel in files
           if rel.startswith("Source/") and rel.lower().endswith(".md")
           and "/ThirdParty/" not in rel
           and rel.rsplit("/", 1)[-1] not in ALLOWED_SOURCE_MARKDOWN]
    if bad:
        errors.append("developer documents are tracked under Source/; move them to docs/dev/<Module>/ "
                      f"(only {', '.join(sorted(ALLOWED_SOURCE_MARKDOWN))} may live there, "
                      f"plus anything under ThirdParty/; HYG-1): {bad}")

    return errors


def codec_scan(binary):
    """ADR 0018 gate G-W1: check-no-video-codecs.sh on one binary. Returns a problem, or None."""
    try:
        result = subprocess.run(["bash", CODEC_SCAN, binary], capture_output=True, text=True)
    except OSError as e:
        return f"cannot run {CODEC_SCAN} (bash and binutils' strings are required): {e}"
    if result.returncode != 0:
        return (f"the codec scan found ffmpeg/OpenH264 in {os.path.basename(binary)}, or could not run "
                f"(ADR 0018 G-W1; docs/webrtc-codec-removal-plan.md):\n{result.stdout}{result.stderr}")
    return None


def filter_plugin_rules(text):
    """Regexes for the [FilterPlugin] entries of a FilterPlugin.ini ('...', '*' and '?' wildcards)."""
    rules = []
    in_section = False
    for line in text.splitlines():
        line = line.strip()
        if not line or line.startswith(";"):
            continue
        if line.startswith("["):
            in_section = line.lower() == "[filterplugin]"
            continue
        if not in_section:
            continue
        out = []
        i = 0
        pattern = line.lstrip("/")
        while i < len(pattern):
            if pattern.startswith("...", i):
                out.append(".*")
                i += 3
            elif pattern[i] == "*":
                out.append("[^/]*")
                i += 1
            elif pattern[i] == "?":
                out.append("[^/]")
                i += 1
            else:
                out.append(re.escape(pattern[i]))
                i += 1
        rules.append(re.compile("^" + "".join(out) + "$", re.IGNORECASE))
    return rules


def check_top_level(rels, uplugin_rel, filter_text):
    """Top-level entries outside the standard folders must be listed in FilterPlugin.ini (FAB-2)."""
    rules = filter_plugin_rules(filter_text) if filter_text is not None else []
    unlisted = sorted(r for r in rels
                      if r != uplugin_rel and r.split("/")[0] not in STANDARD_TOP_DIRS
                      and not any(p.match(r) for p in rules))
    if unlisted:
        return [f"files outside {', '.join(sorted(STANDARD_TOP_DIRS))} that {FILTER_PLUGIN_INI} does not list, "
                f"so BuildPlugin would not package them (FAB-2): {unlisted[:10]}"]
    return []


def check_platforms(desc, uplugin_rel):
    """Platform declarations required by ADR 0001 (FAB-3, WP-F2).

    The plugin has a non-empty SupportedTargetPlatforms, and every module has a
    non-empty PlatformAllowList that names only platforms the plugin supports,
    so a target for any other platform leaves the module out instead of
    building it.
    """
    errors = []
    supported = desc.get("SupportedTargetPlatforms")
    if not isinstance(supported, list) or not supported:
        errors.append(f"{uplugin_rel} has no SupportedTargetPlatforms (ADR 0001)")
        supported = []
    for m in desc.get("Modules", []):
        allow = m.get("PlatformAllowList")
        if not isinstance(allow, list) or not allow:
            errors.append(f"module {m.get('Name')} has no PlatformAllowList in {uplugin_rel} (ADR 0001)")
            continue
        extra = [p for p in allow if supported and p not in supported]
        if extra:
            errors.append(f"module {m.get('Name')} allows {extra}, which SupportedTargetPlatforms "
                          f"{supported} does not list (ADR 0001)")
    return errors


def licence_index_binaries(text):
    """Binary paths THIRD_PARTY_LICENSES.md lists: backticked tokens ending in a binary suffix, in table rows.

    Only table rows count, so prose may mention a binary (for example a removed one)
    without claiming that it ships. Paths are relative to the plugin root.
    """
    listed = set()
    for line in text.splitlines():
        if not line.lstrip().startswith("|"):
            continue
        for token in re.findall(r"`([^`]+)`", line):
            if token.lower().endswith(LICENCE_BINARY_SUFFIXES):
                listed.add(token)
    return listed


def check_licence_index(rels, text):
    """Problems between the shipped prebuilt binaries and THIRD_PARTY_LICENSES.md (ADR 0002 section 5)."""
    shipped = {r for r in rels if r.lower().endswith(LICENCE_BINARY_SUFFIXES)}
    listed = licence_index_binaries(text)
    errors = []
    missing = sorted(shipped - listed)
    if missing:
        errors.append(f"shipped binaries with no entry in {LICENCE_INDEX} (list each as a backticked "
                      f"plugin-relative path in a table row): {missing}")
    extra = sorted(listed - shipped)
    if extra:
        errors.append(f"{LICENCE_INDEX} names binaries that are not in the package: {extra}")
    return errors


def check_package(zip_path, plugin_name, excluded_modules, engine_version):
    """Return a list of problems found in the zip. Empty means it passes."""
    errors = []
    with zipfile.ZipFile(zip_path) as z:
        names = [n for n in z.namelist() if not n.endswith("/")]
        root = plugin_name + "/"
        outside = [n for n in names if not n.startswith(root)]
        if outside:
            errors.append(f"entries outside the {root} folder: {outside[:5]}")
        rels = [n[len(root):] for n in names if n.startswith(root)]
        relset = set(rels)

        uplugin_rel = plugin_name + ".uplugin"
        modules = []
        if uplugin_rel not in relset:
            errors.append(f"{uplugin_rel} is missing")
        else:
            try:
                desc = json.loads(z.read(root + uplugin_rel).decode("utf-8-sig"))
                modules = [m.get("Name") for m in desc.get("Modules", [])]
                errors.extend(check_platforms(desc, uplugin_rel))
                if desc.get("EngineVersion") != engine_version:
                    errors.append(f"{uplugin_rel} has EngineVersion {desc.get('EngineVersion')!r}, not {engine_version!r} (ADR 0014)")
            except (ValueError, UnicodeDecodeError) as e:
                errors.append(f"{uplugin_rel} is not valid JSON: {e}")
        if uplugin_rel in relset and not modules:
            errors.append(f"{uplugin_rel} lists no modules")
        filter_text = None
        if FILTER_PLUGIN_INI in relset:
            filter_text = z.read(root + FILTER_PLUGIN_INI).decode("utf-8-sig", errors="replace")
        errors.extend(check_top_level(rels, uplugin_rel, filter_text))
        if LICENCE_INDEX in relset:
            errors.extend(check_licence_index(
                rels, z.read(root + LICENCE_INDEX).decode("utf-8-sig", errors="replace")))

    for m in modules:
        if m in excluded_modules:
            errors.append(f"{uplugin_rel} still lists excluded module {m}")
        elif f"Source/{m}/{m}.Build.cs" not in relset:
            errors.append(f"module {m} is listed but Source/{m}/{m}.Build.cs is not in the package")
    for m in excluded_modules:
        leaked = [r for r in rels if r.startswith(f"Source/{m}/")]
        if leaked:
            errors.append(f"excluded module {m} has files in the package: {leaked[:5]}")

    top_dirs = {r.split("/")[0] for r in rels if "/" in r}
    for d in FORBIDDEN_TOP_DIRS:
        if d in top_dirs:
            errors.append(f"{d}/ must not be in a source package")

    forbidden = [glob_to_regex(g) for g in FORBIDDEN_FILE_GLOBS]
    bad = [r for r in rels if any(p.match(r) for p in forbidden)]
    if bad:
        errors.append(f"debug symbols or scripts in the package: {bad}")

    md = [r for r in rels if r.lower().endswith(".md")]
    dev_docs = [r for r in md
                if not (r in ALLOWED_ROOT_MARKDOWN or "/ThirdParty/" in "/" + r)]
    if dev_docs:
        errors.append("developer documents in the package (add an exclude-files.txt rule, "
                      f"move them out of the plugin, or allow them in fab-package.py): {dev_docs}")

    prebuilt = [r for r in rels if any(s in r.lower() for s in FORBIDDEN_NAME_SUBSTRINGS)]
    if prebuilt:
        errors.append("prebuilt o3ds core or FlatBuffers libraries in the package; the core is compiled "
                      f"from source by Open3DStreamCore (WP-F1): {prebuilt}")

    required = list(REQUIRED_FILES)
    if WEBRTC_MODULE in modules:
        # ADR 0018 G-W2. The licence index check above makes THIRD_PARTY_LICENSES.md list them.
        required += LIVEKIT_BINARIES + [LIVEKIT_DIR + n for n in LIVEKIT_NOTICES]
    for req in required:
        if req not in relset:
            errors.append(f"required file missing: {req}")
    return errors


def _fixture_zip(path, drop=(), add=None):
    """A minimal package that passes check_package, minus the files in drop plus the files in add."""
    files = {
        "Open3DBroadcast.uplugin": json.dumps({
            "FileVersion": 3, "EngineVersion": "5.7.0", "SupportedTargetPlatforms": ["Win64"],
            "Modules": [{"Name": "M", "PlatformAllowList": ["Win64"]}]}),
        "Source/M/M.Build.cs": "// build",
        "Source/ThirdParty/Open3DStreamCore/SYNC_STAMP.txt": "stamp",
        "Resources/Icon128.png": "png",
        "Config/FilterPlugin.ini": "[FilterPlugin]\n/CHANGELOG.md\n/THIRD_PARTY_LICENSES.md\n",
        "CHANGELOG.md": "# Changelog",
        "THIRD_PARTY_LICENSES.md": "| Component | Files |\n| --- | --- |\n| Foo | `Source/M/ThirdParty/foo/foo.lib` |\n"
                                   "Prose may mention `old.lib` or `foo.lib` without claiming it ships.\n",
        "Source/M/ThirdParty/foo/foo.lib": "lib",
    }
    files.update(add or {})
    with zipfile.ZipFile(path, "w") as z:
        for rel, data in files.items():
            if rel not in drop:
                z.writestr("Open3DBroadcast/" + rel, data)


def self_test():
    root = tempfile.mkdtemp(prefix="o3d-fab-package-")
    failures = []
    try:
        def run(name, expect, **kw):
            path = os.path.join(root, name + ".zip")
            _fixture_zip(path, **kw)
            errors = check_package(path, "Open3DBroadcast", [], "5.7.0")
            found = "\n".join(errors)
            if expect is None:
                if errors:
                    failures.append(f"{name}: expected no problems, got:\n{found}")
            elif expect not in found:
                failures.append(f"{name}: expected '{expect}', got:\n{found or '(no problems)'}")

        run("consistent", None)
        run("no-changelog", "required file missing: CHANGELOG.md", drop=("CHANGELOG.md",))
        run("unlisted-binary", "no entry in THIRD_PARTY_LICENSES.md",
            add={"Source/M/ThirdParty/bar/bar.dll": "dll", "Source/M/ThirdParty/baz/baz.a": "a"})
        run("unshipped-entry", "names binaries that are not in the package",
            drop=("Source/M/ThirdParty/foo/foo.lib",))
        run("no-index", "required file missing: THIRD_PARTY_LICENSES.md", drop=("THIRD_PARTY_LICENSES.md",))

        # ADR 0018 gate G-W2: with WebRTC in the package, livekit_ffi's binaries and notices ship.
        lk = "Source/Open3DTransportWebRTC/ThirdParty/livekit_ffi/"
        webrtc = {
            "Open3DBroadcast.uplugin": json.dumps({
                "FileVersion": 3, "EngineVersion": "5.7.0", "SupportedTargetPlatforms": ["Win64"],
                "Modules": [{"Name": "M", "PlatformAllowList": ["Win64"]},
                            {"Name": "Open3DTransportWebRTC", "PlatformAllowList": ["Win64"]}]}),
            "Source/Open3DTransportWebRTC/Open3DTransportWebRTC.Build.cs": "// build",
            lk + "bin/Win64/livekit_ffi.dll": "dll",
            lk + "lib/Win64/livekit_ffi.dll.lib": "lib",
            "THIRD_PARTY_LICENSES.md": "| Component | Files |\n| --- | --- |\n| Foo | `Source/M/ThirdParty/foo/foo.lib` |\n"
                                       f"| livekit_ffi | `{lk}bin/Win64/livekit_ffi.dll`, `{lk}lib/Win64/livekit_ffi.dll.lib` |\n",
        }
        webrtc.update({lk + n: "text" for n in LIVEKIT_NOTICES})
        run("webrtc-complete", None, add=webrtc)
        for n in LIVEKIT_NOTICES:
            run(f"webrtc-no-{n}", f"required file missing: {lk}{n}", add={k: v for k, v in webrtc.items() if k != lk + n})
        run("webrtc-no-dll", f"required file missing: {lk}bin/Win64/livekit_ffi.dll",
            add={k: v for k, v in webrtc.items() if not k.endswith("livekit_ffi.dll")})

        # ADR 0018 gate G-W1: the codec scan on livekit_ffi.dll decides, and a hit fails.
        for name, data, expect_ok in (("clean", b"lk_client_create\0webrtc", True),
                                      ("ffmpeg", b"lk_client_create\0avcodec_open2\0", False)):
            path = os.path.join(root, f"livekit_ffi-{name}.dll")
            with open(path, "wb") as f:
                f.write(data)
            scan = codec_scan(path)
            if (not scan) != expect_ok:
                failures.append(f"codec_scan {name}: expected {'no problem' if expect_ok else 'a problem'}, got {scan!r}")

        text = "| A | `x/a.dll` `x/b.so` |\n| `c.pdb` | `README.md` |\n- list `x/d.lib`\n"
        if licence_index_binaries(text) != {"x/a.dll", "x/b.so"}:
            failures.append(f"licence_index_binaries: {sorted(licence_index_binaries(text))}")
    finally:
        shutil.rmtree(root, ignore_errors=True)
    if failures:
        print("self-test failed:\n" + "\n".join(failures), file=sys.stderr)
        return 1
    print("self-test passed")
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--plugin-dir", default=DEFAULT_PLUGIN_DIR)
    ap.add_argument("--exclude-modules", default=DEFAULT_EXCLUDE_MODULES)
    ap.add_argument("--exclude-files", default=DEFAULT_EXCLUDE_FILES)
    ap.add_argument("--changelog", default=DEFAULT_CHANGELOG,
                    help="file copied into the package root as CHANGELOG.md (default: the repository's)")
    ap.add_argument("--self-test", action="store_true", help="run the built-in tests and exit")
    ap.add_argument("--out-dir")
    ap.add_argument("--engine-version",
                    help="engine the zip is for, as X.Y or X.Y.Z (ADR 0014); stamped into the staged .uplugin as X.Y.0")
    ap.add_argument("--zip-name", default=None, help="default: <Plugin>-Fab-Source.zip")
    args = ap.parse_args(argv)
    if args.self_test:
        return self_test()
    if not args.out_dir or not args.engine_version:
        ap.error("--out-dir and --engine-version are required")

    try:
        engine_version = parse_engine_version(args.engine_version)
        excluded_modules = read_list(args.exclude_modules)
        exclude_globs = read_list(args.exclude_files)
        os.makedirs(args.out_dir, exist_ok=True)
        stage_root = os.path.join(args.out_dir, "stage")
        plugin_name, stage_dir, files, report = stage(
            os.path.abspath(args.plugin_dir), stage_root, excluded_modules, exclude_globs, engine_version,
            os.path.abspath(args.changelog))
    except InputError as e:
        print(f"::error::fab-package: {e}")
        return 2

    zip_name = args.zip_name or f"{plugin_name}-Fab-Source.zip"
    zip_path = os.path.join(args.out_dir, zip_name)
    write_zip(stage_dir, plugin_name, files, zip_path)

    with open(zip_path + ".manifest.txt", "w", encoding="utf-8", newline="\n") as mf, \
            open(os.path.join(args.out_dir, "binaries.txt"), "w", encoding="utf-8", newline="\n") as bf:
        for rel in files:
            full = os.path.join(stage_dir, rel)
            with open(full, "rb") as f:
                digest = hashlib.sha256(f.read()).hexdigest()
            mf.write(f"{digest}  {os.path.getsize(full):>10}  {rel}\n")
            if rel.lower().endswith(BINARY_SUFFIXES):
                bf.write(full + "\n")

    print(f"Plugin:           {plugin_name}")
    print(f"Engine version:   {engine_version}")
    print(f"Files packaged:   {len(files)}")
    print(f"Modules removed:  {', '.join(report['removed_modules']) or '(none)'}")
    for m in report["absent_modules"]:
        print(f"Module not present, nothing to remove: {m}")
    print(f"Files excluded by rule ({len(report['excluded_files'])}):")
    for rel in report["excluded_files"]:
        print(f"  - {rel}")
    print(f"Zip:              {zip_path} ({os.path.getsize(zip_path)} bytes)")

    errors = report["tree_errors"] + check_package(zip_path, plugin_name, excluded_modules, engine_version)
    staged_livekit = os.path.join(stage_dir, LIVEKIT_BINARIES[0])
    if os.path.isfile(staged_livekit):
        problem = codec_scan(staged_livekit)
        if problem:
            errors.append(problem)
        else:
            print(f"Codec scan:       {LIVEKIT_BINARIES[0]} has no ffmpeg/OpenH264 (ADR 0018 G-W1)")
    summary = os.environ.get("GITHUB_STEP_SUMMARY")
    if summary:
        with open(summary, "a", encoding="utf-8") as s:
            s.write(f"### Fab source package\n\n`{zip_name}`: {len(files)} files. "
                    f"Modules removed: {', '.join(report['removed_modules']) or 'none'}. "
                    f"Files excluded by rule: {len(report['excluded_files'])}.\n\n")
            s.write("Package checks: " + ("**passed**" if not errors else "**failed**") + "\n\n")
            for e in errors:
                s.write(f"- {e}\n")
    if errors:
        for e in errors:
            print(f"::error::fab-package: {e}")
        return 1
    print("[OK] Package checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
