# LE1Access — build / deploy / run helpers. `just` alone lists recipes; the dev loop is `just go`.

set windows-shell := ["pwsh", "-NoProfile", "-NonInteractive", "-Command"]
set dotenv-load := true

game_dir := env_var_or_default("MELE_GAME_DIR", "C:/Program Files (x86)/Steam/steamapps/common/Mass Effect Legendary Edition")
build_dir := "build/ninja"
config := "Release"
trace := "ON"
# Dev harness compiled in (docs/dev-harness.md); it still needs `just arm` to listen.
devserver := "ON"

# The MSVC toolchain is pinned here. Ninja needs cl.exe, link.exe and lib.exe on PATH, which only a
# Developer environment provides, so every cmake step enters one first.
vs := env_var_or_default("VS_INSTALL_DIR", "C:/Program Files (x86)/Microsoft Visual Studio/18/BuildTools")
devshell := 'Import-Module "' + vs + '/Common7/Tools/Microsoft.VisualStudio.DevShell.dll"; Enter-VsDevShell -VsInstallPath "' + vs + '" -SkipAutomaticLocation -DevCmdArguments "-arch=x64 -host_arch=x64" | Out-Null; Set-Location "' + justfile_directory() + '";'

win64 := game_dir / "Game/ME1/Binaries/Win64"

_default:
    @just --list --unsorted

# Stop the game, rebuild + deploy the ASI, relaunch.
go: kill deploy run

# Configure the CMake build tree (Ninja, single-config: pass config=Debug for a debug tree).
configure:
    {{ devshell }} cmake -B {{ build_dir }} -S . -G Ninja -DCMAKE_BUILD_TYPE={{ config }} -DMELE_GAME_DIR="{{ game_dir }}" -DLE1ACCESS_TRACE_EVENTS={{ trace }} -DLE1ACCESS_DEVSERVER={{ devserver }}

[private]
configured:
    @if (-not (Test-Path "{{ build_dir }}/CMakeCache.txt")) { {{ just_executable() }} configure }

# Build LE1Access.asi and LELAccess.asi (the launcher plugin).
build: configured
    {{ devshell }} cmake --build {{ build_dir }} --target LE1Access LELAccess

# Graph kernel conformance tests + the kernel include-boundary check. No game needed.
test: configured
    {{ devshell }} cmake --build {{ build_dir }} --target GraphTests; if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }; ctest --test-dir {{ build_dir }} --output-on-failure; exit $LASTEXITCODE

# Build and copy the ASIs + PDBs into Game/ME1/Binaries/Win64/ASI and Game/Launcher/ASI.
deploy: configured
    {{ devshell }} cmake --build {{ build_dir }} --target deploy

# Launch LE1 through Steam (the exe needs the EA app's Steam auth; a direct exec just exits).
# LEBinkProxy reads `-game 1 -autoterminate` in the launcher and boots straight into LE1.
# Steam asks once to confirm launch arguments passed through a URL.
steam_appid := "1328670"
# Launches through Steam WITHOUT arguments: steam://run with arguments makes Steam show a security
# prompt that silently blocks every later launch until answered. Put `-game 1 -autoterminate` in the
# game's Steam launch options instead (Properties → General); that skips the LE launcher into LE1.
run:
    Start-Process "steam://rungameid/{{ steam_appid }}"

# Kill a running LE1 so the ASI can be overwritten.
kill:
    Stop-Process -Name MassEffect1, MassEffectLauncher -ErrorAction SilentlyContinue; exit 0

# Print the mod log.
log:
    Get-Content "{{ win64 }}/ASI/LE1Access.log"

# Print the ASI loader's log.
proxylog:
    Get-Content "{{ win64 }}/bink2w64_proxy.log"

# ---- dev harness (docs/dev-harness.md) ----------------------------------------------------------

dev_port := "8775"
# System32 curl: the MSYS2 curl on PATH mangles URL arguments.
curl := '& "$env:SystemRoot/System32/curl.exe" -s'

# Write the runtime marker so the next launch starts the dev server.
arm:
    Set-Content -Path "{{ win64 }}/ASI/LE1Access.devserver" -Value "{{ dev_port }}"

# Remove the marker: the next launch starts no server.
disarm:
    Remove-Item "{{ win64 }}/ASI/LE1Access.devserver" -ErrorAction SilentlyContinue; exit 0

# Any endpoint: just dev 'status' / just dev 'plot?kind=bool&id=812'
dev path="health":
    {{ curl }} "http://127.0.0.1:{{ dev_port }}/{{ path }}"

dev-health:
    {{ curl }} "http://127.0.0.1:{{ dev_port }}/health"

dev-status:
    {{ curl }} "http://127.0.0.1:{{ dev_port }}/status"

dev-log tail="50":
    {{ curl }} "http://127.0.0.1:{{ dev_port }}/log?tail={{ tail }}"

dev-speech since="0":
    {{ curl }} "http://127.0.0.1:{{ dev_port }}/speech?since={{ since }}"

# Console command (POSTed, so no URL encoding): just dev-exec "AT BIOA_STA00"
dev-exec cmd:
    {{ curl }} --data-binary "{{ cmd }}" "http://127.0.0.1:{{ dev_port }}/exec"

# Keys: just dev-input "Down,Enter" [graph|game]
dev-input keys mode="":
    {{ curl }} "http://127.0.0.1:{{ dev_port }}/input?keys={{ keys }}&mode={{ mode }}"

dev-shot:
    {{ curl }} "http://127.0.0.1:{{ dev_port }}/screenshot"
