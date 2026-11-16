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
# Ninja only records header deps when cl's /showIncludes lines match the prefix CMake saved at
# configure, so cl is pinned to English (VSLANG=1033, needs the en-US Build Tools language pack) and
# the console to UTF-8. Changing either means deleting build/ninja and build/release.
vs := env_var_or_default("VS_INSTALL_DIR", "C:/Program Files (x86)/Microsoft Visual Studio/18/BuildTools")
devshell := '$env:VSLANG = "1033"; [Console]::OutputEncoding = [Text.UTF8Encoding]::new($false); Import-Module "' + vs + '/Common7/Tools/Microsoft.VisualStudio.DevShell.dll"; Enter-VsDevShell -VsInstallPath "' + vs + '" -SkipAutomaticLocation -DevCmdArguments "-arch=x64 -host_arch=x64" | Out-Null; Set-Location "' + justfile_directory() + '";'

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

# Build LE1Access.asi (the stub) + LE1Access.core.dll, and LELAccess.asi (the launcher plugin).
build: configured
    {{ devshell }} cmake --build {{ build_dir }} --target LE1AccessStub LE1Access LELAccess

# Graph kernel conformance tests + the kernel include-boundary check. No game needed.
test: configured
    {{ devshell }} cmake --build {{ build_dir }} --target GraphTests; if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }; ctest --test-dir {{ build_dir }} --output-on-failure; exit $LASTEXITCODE

# SDK layout audit (tools/sdk_layout_audit.py): every SDK field's compiled offset vs the one the SDK
# documents, direct reads of mis-laid-out fields / *_Parms in src/ (outside FIELD_*), and (with the
# reflection dump) documented offsets vs the live game. Fails on a direct read.
sdk-audit:
    {{ devshell }} New-Item -ItemType Directory -Force build/sdk-audit | Out-Null; python -I tools/sdk_layout_audit.py gen build/sdk-audit/probe.cpp; if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }; cl /nologo /TP -DNOMINMAX -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN -D_CRT_SECURE_NO_WARNINGS -D_SILENCE_ALL_CXX17_DEPRECATION_WARNINGS -D_SILENCE_ALL_CXX20_DEPRECATION_WARNINGS /EHsc /Od -std:c++20 /MT /utf-8 /bigobj /permissive /w /Zc:preprocessor- build/sdk-audit/probe.cpp /Fobuild/sdk-audit/ /Febuild/sdk-audit/probe.exe /link user32.lib | Out-Null; if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }; build/sdk-audit/probe.exe > build/sdk-audit/mismatches.tsv; python -I tools/sdk_layout_audit.py report build/sdk-audit/mismatches.tsv reference/ghidra/types.tsv; exit $LASTEXITCODE

# Build and copy the ASIs + PDBs into Game/ME1/Binaries/Win64/ASI and Game/Launcher/ASI.
deploy: configured
    {{ devshell }} cmake --build {{ build_dir }} --target deploy

# Tester zip in dist/, extracted into the game folder (cmake/Package.cmake). Built in its own tree
# with the research trace and the dev harness compiled out; needs python + ffmpeg for the AD WAVs.
# The binaries are always rebuilt from scratch: Ninja's MSVC header deps are unreliable here
# (localized /showIncludes), and a stale object once shipped a Recipe with an old layout.
package:
    {{ devshell }} cmake -B build/release -S . -G Ninja -DCMAKE_BUILD_TYPE=Release -DMELE_GAME_DIR="{{ game_dir }}" -DLE1ACCESS_TRACE_EVENTS=OFF -DLE1ACCESS_DEVSERVER=OFF -DLE1ACCESS_BUILD_TESTS=OFF; if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }; ninja -C build/release -t clean LE1AccessStub LE1Access LELAccess; if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }; cmake --build build/release --target package; exit $LASTEXITCODE

# Launch LE1 by starting the LE launcher directly: LEBinkProxy reads `-game 1 -autoterminate` from
# its command line and boots straight into LE1, no Steam launch options needed. (Running
# MassEffect1.exe itself just exits: it needs the launcher's EA/Steam auth. Avoid steam://run with
# arguments: Steam shows a security prompt that silently blocks every later launch until answered.)
launcher_dir := game_dir / "Game/Launcher"
run:
    Start-Process "{{ launcher_dir }}/MassEffectLauncher.exe" -ArgumentList '-game','1','-autoterminate' -WorkingDirectory "{{ launcher_dir }}"

# Hot reload (docs/hot-reload.md): build, then swap the new LE1Access.core.dll into the running
# game. Needs a game started with the dev marker (`just arm`). The stub (LE1Access.asi) loads only
# at game start: a change to it needs `just go`.
reload: build
    @$ErrorActionPreference = 'Stop'; \
    if (-not (Get-Process -Name MassEffect1 -ErrorAction SilentlyContinue)) { Write-Error '[reload] LE1 is not running; `just go` starts it'; exit 1 }; \
    $asi = "{{ win64 }}/ASI"; \
    if (-not (Test-Path "$asi/LE1Access.devserver")) { Write-Error '[reload] no dev marker: `just arm`, then restart the game (`just go`)'; exit 1 }; \
    $same = { param($f) (Get-FileHash "{{ build_dir }}/bin/$f").Hash -eq (Get-FileHash "$asi/$f").Hash }; \
    if (-not (& $same 'LE1Access.asi')) { Write-Warning '[reload] LE1Access.asi (the stub) changed too; the game loads it only at start (`just go`)' }; \
    if (& $same 'LE1Access.core.dll') { Write-Host '[reload] LE1Access.core.dll unchanged'; exit 0 }; \
    $log = "$asi/LE1Access.stub.log"; \
    $count = { @(Select-String -Path $log -Pattern 'reload took|reload FAILED|reload ABORTED' -ErrorAction SilentlyContinue).Count }; \
    $before = & $count; \
    try { Copy-Item "{{ build_dir }}/bin/LE1Access.core.pdb" "$asi/" -Force } catch { Write-Warning '[reload] LE1Access.core.pdb is in use (the game keeps it open): crash symbols stay those of the previous build' }; \
    Copy-Item "{{ build_dir }}/bin/LE1Access.core.dll" "$asi/" -Force; \
    $deadline = (Get-Date).AddSeconds(45); \
    while ((& $count) -eq $before) { \
        if ((Get-Date) -gt $deadline) { Write-Error "[reload] the game did not load the new core; see $log"; exit 1 }; \
        Start-Sleep -Milliseconds 250 \
    }; \
    $tail = Get-Content $log -Tail 4; \
    $tail | ForEach-Object { Write-Host "[reload] $_" }; \
    if ($tail -match 'FAILED|ABORTED|STOOD DOWN') { exit 1 }

# Print the stub's log (core loads and reloads).
stublog:
    Get-Content "{{ win64 }}/ASI/LE1Access.stub.log"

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

# ---- cutscene recorder (docs/cutscene-capture.md) ----
# Lossless 1080p60 runs ~1.6 GB per minute. The live capture must not share a disk with the game
# (D: holds it and is a slow virtual disk: frames were dropped there); C: is the NVMe.
capture_dir := env_var_or_default("LE1_CAPTURE_DIR", "C:/LE1Capture")

# Start recording to <capture_dir>/<name>.{mkv,wav,marks.tsv}. The game's PATH may lack ffmpeg: pass ours.
rec-start name:
    New-Item -ItemType Directory -Force "{{ capture_dir }}" | Out-Null; $ff = [uri]::EscapeDataString((Get-Command ffmpeg).Source); {{ curl }} "http://127.0.0.1:{{ dev_port }}/record?out={{ capture_dir }}/{{ name }}&ffmpeg=$ff"

rec-mark text:
    {{ curl }} "http://127.0.0.1:{{ dev_port }}/record?mark={{ text }}"

rec-stop:
    {{ curl }} -m 180 "http://127.0.0.1:{{ dev_port }}/record?stop=1"

rec-status:
    {{ curl }} "http://127.0.0.1:{{ dev_port }}/record"

# Export a capture to the service format: just rec-export opening [from] [to] (seconds or mark names).
rec-export name from="" to="":
    python tools/capture_export.py "{{ capture_dir }}/{{ name }}" {{ if from != "" { "--from " + from } else { "" } }} {{ if to != "" { "--to " + to } else { "" } }}

# Copy the AD service's downloads (script + description audio) into audio-description/.
ad-import from=(env_var("USERPROFILE") / "Downloads"):
    python tools/build_ad.py --import "{{ from }}"

# Install the narration in audio-description/ into the game's ASI folder for the mod.
ad-install:
    python tools/build_ad.py --dest "{{ win64 }}/ASI"
