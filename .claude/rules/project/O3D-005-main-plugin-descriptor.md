---
id: O3D-005
title: Fab descriptor requirements for the main plugin
level: SHOULD
scope: project
paths: ["**/Open3DBroadcast.uplugin"]
verified-by: [review]
targets-failure: project-decision
observed-on: []
rationale: Adapts FAB-001 to this project's engine and platform decisions (ADR 0014, ADR 0001); replaces FAB-001. WebRTC is part of the main plugin (ADR 0018), so this covers the only plugin published.
---
In `Open3DBroadcast.uplugin`, leave `EngineVersion` out (ADR 0014: BuildPlugin stamps a package with its engine, and `fab-package.py --engine-version` stamps each Fab zip), give every module `"PlatformAllowList": [ "Win64" ]` (ADR 0001), and depend only on plugins that ship with the engine. Add `FabURL` once the Fab listing exists.
