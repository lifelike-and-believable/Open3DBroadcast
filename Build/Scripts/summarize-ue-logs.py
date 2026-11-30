#!/usr/bin/env python3
"""Summarise UnrealBuildTool, BuildPlugin and automation test results as Markdown.

Temporary, for the UE 5.9 / 6.0 compile spike (docs/roadmap/engine-version-5.9-6.0-spike.md):
the spike workflow runs the usual build steps with continue-on-error and calls this once at the
end, so each engine leg reports the same numbers. For every log it prints

  - the step's outcome as the workflow passed it in;
  - the "Using Visual Studio ... toolchain" lines;
  - lines about the build environment, build settings or include order (unique build
    environment, "modifies the values of properties", [Upgrade], obsolete include orders,
    BuildSettingsVersion, CS0618);
  - the number of distinct errors and the first 30 of them;
  - distinct warnings grouped by code, and C4996 deprecations grouped by the deprecated symbol.

BuildPlugin compiles the editor and two game targets, so one diagnostic appears several times;
lines are counted once after timestamps are removed. For each automation report (index.json) it
prints the totals and the floor from Build/automation-test-floors.json. For each engine probe of
a source engine (--probe) it prints UBT's result, the existing engine files a build would rewrite
counted by extension, the outdated actions in the -WriteOutdatedActions list by type and how many
produce files under an Engine folder, and UBT's -VeryVerbose reasons.

Logs written by Windows PowerShell's Tee-Object are UTF-16; the encoding is taken from the BOM.

Python 3.8 or later, standard library only. Exit codes: 0 summary written (whatever the builds
did); 2 bad arguments. --self-test parses a generated sample log and report.
"""

import argparse
import collections
import json
import os
import re
import sys
import tempfile

FLOORS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "automation-test-floors.json")

MAX_ERRORS = 30
MAX_ENV_LINES = 25

# A leading UE/UAT timestamp such as "[2026.11.30-10.00.00:123][  0]" or "  12:34:56 ".
TIMESTAMP = re.compile(r"^\s*(\[[^\]]*\]\s*)*(\d{1,2}:\d{2}:\d{2}\s+)?")
TOOLCHAIN = re.compile(r"Using .*toolchain", re.I)
ENVIRONMENT = re.compile(
    r"unique build environment|modifies the values of properties|\[Upgrade\]|BuildSettingsVersion"
    r"|IncludeOrderVersion|include order|is obsolete|CS0618|bOverrideBuildEnvironment",
    re.I)
# MSVC, linker and C# compiler: "File(12,3): error C2039: ...", "x.obj : error LNK2019: ...",
# "Target.cs(16,46): error CS0117: ...".
CODED_ERROR = re.compile(r"\b(?:fatal\s+)?error\s+(?P<code>[A-Z]{1,4}\d{3,5})\s*:", re.I)
CLANG_ERROR = re.compile(r":\d+(:\d+)?:\s*(fatal\s+)?error:")
OTHER_ERROR = re.compile(r"^(ERROR|Error)\s*:|modifies the values of properties|BUILD FAILED|AutomationException")
CODED_WARNING = re.compile(r"\bwarning\s+(?P<code>[A-Z]{1,4}\d{3,5})\s*:\s*(?P<msg>.*)$")
CLANG_WARNING = re.compile(r":\d+(:\d+)?:\s*warning:\s*(?P<msg>.*?)\s*\[(?P<code>-W[^\]]+)\]\s*$")
PLUGIN_PATH = re.compile(r"[\\/]Plugins[\\/]Open3DBroadcast", re.I)
# Engine probe logs: the list after "Building would modify ...", UBT's -VeryVerbose reasons for an
# outdated action, and files under an Engine folder in an -WriteOutdatedActions list.
PATH_LINE = re.compile(r"^([A-Za-z]:)?[\\/]")
PROBE_REASON = re.compile(r"is newer than the last execution|doesn't exist\.|produced by outdated attributes")
ENGINE_PATH = re.compile(r"[\\/]Engine[\\/]", re.I)


def read_text(path):
    with open(path, "rb") as handle:
        data = handle.read()
    if data.startswith(b"\xff\xfe") or data.startswith(b"\xfe\xff"):
        return data.decode("utf-16", errors="replace")
    if data.startswith(b"\xef\xbb\xbf"):
        return data[3:].decode("utf-8", errors="replace")
    return data.decode("utf-8", errors="replace")


def deprecated_symbol(message):
    """The symbol of a C4996 message: 'Name': ... for UE_DEPRECATED, else the message's start."""
    quoted = re.match(r"\s*'([^']+)'", message)
    if quoted:
        return quoted.group(1)
    head = re.split(r"\.\s| - ", message.strip(), maxsplit=1)[0]
    return head[:80]


def summarise_log(text):
    errors = []
    seen_errors = set()
    warnings = collections.OrderedDict()
    toolchains = []
    environment = []
    for raw in text.splitlines():
        line = TIMESTAMP.sub("", raw).rstrip()
        if not line:
            continue
        if TOOLCHAIN.search(line) and line not in toolchains:
            toolchains.append(line)
        if ENVIRONMENT.search(line) and line not in environment:
            environment.append(line)
        warning = CODED_WARNING.search(line) or CLANG_WARNING.search(line)
        if warning:
            warnings.setdefault(line, (warning.group("code"), warning.group("msg")))
            continue
        if CODED_ERROR.search(line) or CLANG_ERROR.search(line) or OTHER_ERROR.search(line.strip()):
            if line not in seen_errors:
                seen_errors.add(line)
                errors.append(line.strip())
    by_code = collections.Counter(code for code, _ in warnings.values())
    deprecations = collections.OrderedDict()
    for line, (code, message) in warnings.items():
        if code != "C4996":
            continue
        entry = deprecations.setdefault(deprecated_symbol(message), {"count": 0, "plugin": 0, "first": line.strip()})
        entry["count"] += 1
        if PLUGIN_PATH.search(line):
            entry["plugin"] += 1
    plugin_warnings = sum(1 for line in warnings if PLUGIN_PATH.search(line))
    return {
        "toolchains": toolchains,
        "environment": environment,
        "errors": errors,
        "warnings": len(warnings),
        "plugin_warnings": plugin_warnings,
        "by_code": by_code,
        "deprecations": deprecations,
    }


def summarise_tests(index_path, floor_key, floors_path=FLOORS):
    report = json.loads(read_text(index_path))
    states = collections.Counter(test.get("state", "?") for test in report.get("tests", []))
    total = sum(states.values())
    ran = total - states.get("Skipped", 0)
    floors = json.loads(read_text(floors_path))
    failed = [test.get("fullTestPath") or test.get("testDisplayName", "?")
              for test in report.get("tests", []) if test.get("state") not in ("Success", "Skipped")]
    return {"total": total, "ran": ran, "passed": states.get("Success", 0), "skipped": states.get("Skipped", 0),
            "failed": failed, "floor": floors.get(floor_key)}


def summarise_probe(text, actions_path):
    """An engine probe (Setup-UE.ps1, Test-NoEngineBuild.ps1): what UBT would change, and why."""
    would_modify = collections.Counter()
    reasons = []
    makefile = []
    result = None
    listing = False
    for raw in text.splitlines():
        line = TIMESTAMP.sub("", raw).strip()
        if line.startswith("Building would modify the following existing engine files"):
            listing = True
            continue
        if listing:
            if not line:
                continue
            if PATH_LINE.match(line):
                would_modify[os.path.splitext(line)[1].lower() or "(none)"] += 1
                continue
            listing = False
        if PROBE_REASON.search(line) and line not in reasons:
            reasons.append(line)
        if line.startswith("Creating makefile for") and line not in makefile:
            makefile.append(line)
        if line.startswith("Result:"):
            result = line
    actions = by_type = engine_actions = None
    if actions_path and os.path.isfile(actions_path):
        listed = json.loads(read_text(actions_path)).get("Actions", [])
        actions = len(listed)
        by_type = collections.Counter(a.get("Type", "?") for a in listed)
        engine_actions = sum(1 for a in listed if any(ENGINE_PATH.search(i) for i in a.get("ProducedItems", [])))
    return {"would_modify": would_modify, "reasons": reasons, "makefile": makefile, "result": result,
            "actions": actions, "by_type": by_type, "engine_actions": engine_actions}


def render_probe(label, outcome, log_path, actions_path):
    out = ["### {} ({})".format(label, outcome or "not run"), ""]
    if not log_path or not os.path.isfile(log_path):
        out += ["No log at `{}`.".format(log_path), ""]
        return out
    p = summarise_probe(read_text(log_path), actions_path)
    out.append("Log: `{}`".format(log_path))
    out.append("")
    if p["result"]:
        out.append("- UBT: `{}`".format(fence(p["result"])))
    for line in p["makefile"]:
        out.append("- `{}`".format(fence(line)))
    total = sum(p["would_modify"].values())
    if total:
        out.append("- Existing engine files a build would rewrite: {} ({})".format(
            total, ", ".join("`{}` {}".format(ext, n) for ext, n in sorted(p["would_modify"].items()))))
    else:
        out.append("- Existing engine files a build would rewrite: none listed")
    if p["actions"] is None:
        out.append("- No action list at `{}` (UBT stops before writing it when it refuses).".format(actions_path))
    else:
        out.append("- Outdated actions listed: {} ({}); producing files under an Engine folder: {}".format(
            p["actions"], ", ".join("{} {}".format(k, n) for k, n in sorted(p["by_type"].items())) or "none",
            p["engine_actions"]))
    out.append("")
    if p["reasons"]:
        out += ["Why UBT considers actions outdated (first {}):".format(min(MAX_ERRORS, len(p["reasons"]))), "", "```"]
        out += [r[:400] for r in p["reasons"][:MAX_ERRORS]]
        out += ["```", ""]
    return out


def fence(text):
    return text.replace("`", "'")


def render_log(label, outcome, path):
    out = ["### {} ({})".format(label, outcome or "not run"), ""]
    if not path or not os.path.isfile(path):
        out += ["No log at `{}`.".format(path), ""]
        return out
    s = summarise_log(read_text(path))
    out.append("Log: `{}`".format(path))
    out.append("")
    for line in s["toolchains"]:
        out.append("- Toolchain: `{}`".format(fence(line)))
    out.append("- Errors: {} distinct".format(len(s["errors"])))
    out.append("- Warnings: {} distinct, {} in plugin sources".format(s["warnings"], s["plugin_warnings"]))
    if s["by_code"]:
        out.append("- Warnings by code: " + ", ".join("{} {}".format(c, n) for c, n in s["by_code"].most_common()))
    out.append("")
    if s["deprecations"]:
        out += ["| Deprecated (C4996) | Distinct | In plugin sources | First |", "|---|---|---|---|"]
        for symbol, entry in s["deprecations"].items():
            out.append("| `{}` | {} | {} | `{}` |".format(
                fence(symbol).replace("|", "\\|"), entry["count"], entry["plugin"],
                fence(entry["first"][:200]).replace("|", "\\|")))
        out.append("")
    if s["environment"]:
        out += ["Build environment, settings and include order:", "", "```"]
        out += s["environment"][:MAX_ENV_LINES]
        if len(s["environment"]) > MAX_ENV_LINES:
            out.append("... {} more".format(len(s["environment"]) - MAX_ENV_LINES))
        out += ["```", ""]
    if s["errors"]:
        out += ["First {} distinct errors:".format(min(MAX_ERRORS, len(s["errors"]))), "", "```"]
        out += [e[:400] for e in s["errors"][:MAX_ERRORS]]
        out += ["```", ""]
    return out


def render_tests(label, index_path, floor_key, floors_path=FLOORS):
    out = ["### {}".format(label), ""]
    if not index_path or not os.path.isfile(index_path):
        out += ["No report at `{}` (tests not run, or the editor did not write one).".format(index_path), ""]
        return out
    t = summarise_tests(index_path, floor_key, floors_path)
    floor = "floor {} `{}`".format(t["floor"], floor_key) if t["floor"] is not None else "no floor `{}`".format(floor_key)
    out.append("- {} test(s), {} ran ({}), {} passed, {} failed or not finished, {} skipped".format(
        t["total"], t["ran"], floor, t["passed"], len(t["failed"]), t["skipped"]))
    for name in t["failed"][:20]:
        out.append("  - failed: `{}`".format(fence(name)))
    out.append("")
    return out


def self_test():
    sample = "\n".join([
        "[2026.11.30-10.00.00:000][  0]Using Visual Studio 2026 14.50.35738 toolchain (C:\\VS\\MSVC\\14.50.35738) and Windows 10.0.26100.0 SDK (C:\\SDK).",
        "C:\\w\\ProjectSandbox\\Source\\ProjectSandboxEditor.Target.cs(16,26): warning CS0618: 'EngineIncludeOrderVersion.Unreal5_8' is obsolete: 'The Unreal 5.8 include order is deprecated and will be unsupported in 6.0.'",
        "ProjectSandboxEditor modifies the values of properties:",
        "C:\\t\\HostProject\\Plugins\\Open3DBroadcast\\Source\\A.cpp(31): warning C4996: 'FCoreDelegates::OnPostEngineInit': Use OnPostEngineInitDelegate. Please update your code to the new API before upgrading to the next release, otherwise your project will no longer compile.",
        "C:\\t\\HostProject\\Plugins\\Open3DBroadcast\\Source\\A.cpp(31): warning C4996: 'FCoreDelegates::OnPostEngineInit': Use OnPostEngineInitDelegate. Please update your code to the new API before upgrading to the next release, otherwise your project will no longer compile.",
        "C:\\t\\HostProject\\Plugins\\Open3DBroadcast\\Source\\B.cpp(7): warning C4996: 'DeprecatedLog': Use UE_LOGF in place of UE_LOG. Change %s to %ls. Please update your code.",
        "C:\\t\\HostProject\\Plugins\\Open3DBroadcast\\Source\\B.cpp(9): warning C4996: 'DeprecatedLog': Use UE_LOGF in place of UE_LOG. Change %s to %ls. Please update your code.",
        "C:\\t\\HostProject\\Plugins\\Open3DBroadcast\\Source\\C.cpp(3): warning C4996: Use UE_LOGF_REF in place of UE_LOG_REF - Please update your code to the new API.",
        "C:\\UE\\Engine\\Source\\Runtime\\X.h(5): warning C4668: 'FOO' is not defined as a preprocessor macro",
        "C:\\t\\HostProject\\Plugins\\Open3DBroadcast\\Source\\D.cpp(12): error C2039: 'Foo': is not a member of 'Bar'",
        "[2026.11.30-10.00.01:000][  0]C:\\t\\HostProject\\Plugins\\Open3DBroadcast\\Source\\D.cpp(12): error C2039: 'Foo': is not a member of 'Bar'",
        "Module.Open3DSender.obj : error LNK2019: unresolved external symbol Baz",
        "ERROR: BUILD FAILED",
        "This line mentions an error but is not one.",
    ])
    report = {"tests": [{"fullTestPath": "Open3DBroadcast.A.B.C", "state": "Success"},
                        {"fullTestPath": "Open3DBroadcast.A.B.D", "state": "Fail"},
                        {"fullTestPath": "Open3DBroadcast.A.B.E", "state": "Skipped"}]}
    root = tempfile.mkdtemp(prefix="o3d-ue-logs-")
    log_path = os.path.join(root, "build.log")
    with open(log_path, "wb") as handle:
        handle.write(b"\xff\xfe" + sample.encode("utf-16-le"))
    index_path = os.path.join(root, "index.json")
    with open(index_path, "wb") as handle:
        handle.write(b"\xef\xbb\xbf" + json.dumps(report).encode("utf-8"))
    floors_path = os.path.join(root, "floors.json")
    with open(floors_path, "w") as handle:
        json.dump({"plugin": 2}, handle)

    probe_log = "\n".join([
        "Creating makefile for UnrealEditor (BuildConfiguration.xml is newer)",
        "UnrealEditor.version: Prerequisite C:\\UE\\Engine\\Binaries\\Win64\\UnrealEditor-Foo.dll is newer than the last execution of the action: 11/30/2026 vs 11/24/2026",
        "Building would modify the following existing engine files:",
        "",
        "C:\\UE\\Engine\\Binaries\\Win64\\UnrealEditor.modules",
        "",
        "C:\\UE\\Engine\\Binaries\\Win64\\UnrealEditor.uclasses",
        "C:\\UE\\Engine\\Plugins\\Animation\\LiveLink\\Binaries\\Win64\\UnrealEditor.modules",
        "C:\\UE\\Engine\\Binaries\\Win64\\UnrealEditor.version",
        "C:\\UE\\Engine\\Binaries\\Win64\\UnrealEditor.target",
        "",
        "Please build from an IDE instead.",
        "Result: Failed (FailedDueToEngineChange)",
    ])
    probe_log_path = os.path.join(root, "probe.log")
    with open(probe_log_path, "wb") as handle:
        handle.write(b"\xff\xfe" + probe_log.encode("utf-16-le"))
    probe_json = {"Environment": {}, "Actions": [
        {"Type": "Link", "StatusDescription": "UnrealEditor-Foo.dll", "ProducedItems": ["C:\\UE\\Engine\\Binaries\\Win64\\UnrealEditor-Foo.dll"]},
        {"Type": "Link", "StatusDescription": "UnrealEditor-Open3DSender.dll", "ProducedItems": ["C:\\w\\Plugins\\Open3DBroadcast\\Binaries\\Win64\\UnrealEditor-Open3DSender.dll"]},
        {"Type": "WriteMetadata", "StatusDescription": "UnrealEditor.version", "ProducedItems": ["C:\\UE\\Engine\\Binaries\\Win64\\UnrealEditor.version"]},
    ]}
    probe_json_path = os.path.join(root, "probe.json")
    with open(probe_json_path, "w") as handle:
        json.dump(probe_json, handle)

    s = summarise_log(read_text(log_path))
    t = summarise_tests(index_path, "plugin", floors_path)
    p = summarise_probe(read_text(probe_log_path), probe_json_path)
    probe_text = "\n".join(render_probe("probe", "failure", probe_log_path, probe_json_path)
                            + render_probe("missing", "skipped", os.path.join(root, "none.log"), os.path.join(root, "none.json")))
    text = "\n".join(render_log("sample", "failure", log_path) + render_tests("tests", index_path, "plugin", floors_path))
    checks = [
        ("toolchain line", len(s["toolchains"]) == 1 and "14.50.35738" in s["toolchains"][0]),
        ("4 distinct errors", len(s["errors"]) == 4),
        ("6 distinct warnings", s["warnings"] == 6),
        ("warnings by code", s["by_code"] == collections.Counter({"C4996": 4, "CS0618": 1, "C4668": 1})),
        ("4 in plugin sources", s["plugin_warnings"] == 4),
        ("deprecated symbols", list(s["deprecations"]) == ["FCoreDelegates::OnPostEngineInit", "DeprecatedLog",
                                                          "Use UE_LOGF_REF in place of UE_LOG_REF"]),
        ("DeprecatedLog count", s["deprecations"]["DeprecatedLog"]["count"] == 2),
        ("environment lines", any("modifies the values" in e for e in s["environment"])
         and any("Unreal5_8" in e for e in s["environment"])),
        ("test totals", (t["total"], t["ran"], t["passed"], t["skipped"], t["failed"], t["floor"])
         == (3, 2, 1, 1, ["Open3DBroadcast.A.B.D"], 2)),
        ("rendered", "| `DeprecatedLog` | 2 | 2 |" in text and "floor 2 `plugin`" in text),
        ("probe: files to rewrite by extension", p["would_modify"] == collections.Counter(
            {".modules": 2, ".uclasses": 1, ".version": 1, ".target": 1})),
        ("probe: result", p["result"] == "Result: Failed (FailedDueToEngineChange)"),
        ("probe: reasons", len(p["reasons"]) == 1 and "UnrealEditor-Foo.dll is newer" in p["reasons"][0]),
        ("probe: makefile line", p["makefile"] == ["Creating makefile for UnrealEditor (BuildConfiguration.xml is newer)"]),
        ("probe: actions", (p["actions"], p["by_type"], p["engine_actions"])
         == (3, collections.Counter({"Link": 2, "WriteMetadata": 1}), 2)),
        ("probe rendered", "rewrite: 5 (`.modules` 2," in probe_text and "Link 2, WriteMetadata 1); producing files under an Engine folder: 2" in probe_text
         and "No log at" in probe_text),
    ]
    failed = [name for name, ok in checks if not ok]
    for name in failed:
        print("  FAILED: " + name)
    print("self-test " + ("passed" if not failed else "FAILED"))
    return 0 if not failed else 1


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--title", default="UE build summary")
    parser.add_argument("--log", nargs=3, action="append", default=[], metavar=("LABEL", "OUTCOME", "PATH"),
                        help="a build log and the outcome of the step that wrote it (repeatable)")
    parser.add_argument("--tests", nargs=3, action="append", default=[], metavar=("LABEL", "INDEX_JSON", "FLOOR_KEY"),
                        help="an automation report and its floor key (repeatable)")
    parser.add_argument("--probe", nargs=4, action="append", default=[], metavar=("LABEL", "OUTCOME", "LOG", "ACTIONS_JSON"),
                        help="an engine probe log and its -WriteOutdatedActions list (repeatable)")
    parser.add_argument("--out", help="write the Markdown here (UTF-8) instead of stdout")
    parser.add_argument("--self-test", action="store_true", help="parse a generated sample log and report")
    args = parser.parse_args(argv)
    if args.self_test:
        return self_test()
    if not args.log and not args.tests and not args.probe:
        parser.error("pass at least one --log, --tests or --probe")
    lines = ["## " + args.title, ""]
    for label, outcome, log_path, actions_path in args.probe:
        lines += render_probe(label, outcome, log_path, actions_path)
    for label, outcome, path in args.log:
        lines += render_log(label, outcome, path)
    for label, index_path, floor_key in args.tests:
        lines += render_tests(label, index_path, floor_key)
    text = "\n".join(lines) + "\n"
    if args.out:
        with open(args.out, "w", encoding="utf-8") as handle:
            handle.write(text)
    else:
        sys.stdout.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
