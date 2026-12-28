# ProjectSandbox

This is a minimal Unreal Engine project used for testing and developing the Open3DBroadcast plugin.

## Purpose

The ProjectSandbox serves as:
- **Development environment** for the plugin
- **Test harness** for automation tests
- **Integration testing** platform
- **CI/CD build validation**

## Setup

Build the editor target, then open `ProjectSandbox.uproject` with Unreal Engine 5.8. The plugin is in the project, so there is nothing to link.

```powershell
& "C:\Program Files\Epic Games\UE_5.8\Engine\Build\BatchFiles\Build.bat" ProjectSandboxEditor Win64 Development "-Project=$PWD\ProjectSandbox\ProjectSandbox.uproject" -WaitMutex
```

## Structure

```
ProjectSandbox/
├── ProjectSandbox.uproject    # Project file
├── Config/                    # Project configuration
│   ├── DefaultEngine.ini
│   ├── DefaultGame.ini
│   └── DefaultEditor.ini
├── Content/                   # Project content (minimal)
└── Plugins/
    └── Open3DBroadcast/       # The plugin
```

## Testing

### Automation Tests

Run automation tests using the provided script:

```powershell
.\Build\Scripts\Run-AutomationTests.ps1 `
  -UEPath "C:\Program Files\Epic Games\UE_5.8" `
  -ProjectFile "$PWD\ProjectSandbox\ProjectSandbox.uproject" `
  -TestFilter "Open3DBroadcast"
```

### Manual Testing

Follow the [Quick Start](Plugins/Open3DBroadcast/USER_GUIDE.md#quick-start) in the plugin's user guide: an **O3D Sender** on an animated character and a LiveLink source over **Loopback**.

## CI/CD Usage

The CI/CD workflows use this sandbox project for:

1. **Build Validation** - Ensures the plugin loads correctly
2. **Automation Tests** - Runs the `Open3DBroadcast` automation tests from the editor-only `Open3DBroadcastTests` module headless

See `.github/workflows/` for workflow configurations.

## Notes

- **Minimal Content**: This project contains minimal content to keep repository size small
- **Engine Version**: UE 5.8 (`EngineAssociation` in `ProjectSandbox.uproject`); the plugins also support UE 5.9 (ADR 0019), built from a worktree of its own with that engine's `Build.bat`
- **No Game Code**: This is a plugin-only project with no custom game modules

## Troubleshooting

### Plugin Not Found

If the plugin doesn't appear:

1. Verify `ProjectSandbox/Plugins/Open3DBroadcast/Open3DBroadcast.uplugin` exists
2. Check the plugin is enabled: **Edit → Plugins** → search "Open3D Broadcast"
3. Regenerate project files and rebuild

### Build Errors

If you get build errors:

1. Ensure the plugin source is up to date
2. Delete `Saved/`, `Intermediate/`, and `Binaries/` directories
3. Regenerate project files (right-click .uproject → Generate Visual Studio project files)

### Version Mismatch

The project is associated with Unreal Engine 5.8 (`"EngineAssociation": "5.8"`); the plugins support UE 5.8 and 5.9 (ADR 0019). Open the project with UE 5.8. To build or test on UE 5.9, use a separate git worktree (`Binaries/` and `Intermediate/` are per engine) and that engine's `Build.bat` with `-Project=`, as `Build/README.md` describes; don't let the editor convert the project in the 5.8 worktree. Other engine versions are not supported.
