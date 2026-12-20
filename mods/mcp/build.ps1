# Run scripts/build.ps1 first. Only -Test launches the synthetic host.
param([switch]$Test)
$ErrorActionPreference = "Stop"
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
$build = Join-Path $root "build"
$out = Join-Path $root "installer\out"
. "$root\scripts\vsenv.ps1"
$target = if ($Test) { "cubays_mcp_test_host" } else { "cubays_mcp" }
cmake --build $build --target $target
if ($LASTEXITCODE) { throw "C++ build failed" }

$python = "$build\mcp-env\Scripts\python.exe"
if (-not (Test-Path $python)) {
    python -m venv "$build\mcp-env"
    if ($LASTEXITCODE) { throw "Python environment creation failed" }
}
& $python -m pip install --disable-pip-version-check --only-binary=:all: -r "$PSScriptRoot\requirements.txt"
if ($LASTEXITCODE) { throw "Bridge dependencies unavailable" }
$env:PYTHONDONTWRITEBYTECODE = "1"
& $python "$PSScriptRoot\test_guide.py"
if ($LASTEXITCODE) { throw "MCP guide tests failed" }
if ($Test) {
    & $python "$PSScriptRoot\test_vocals.py"
    if ($LASTEXITCODE) { throw "Vocal tests failed" }
    & $python "$PSScriptRoot\test_bridge.py"
    if ($LASTEXITCODE) { throw "MCP test failed" }
}

$version = (Get-Content -Raw "$PSScriptRoot\mod.json" | ConvertFrom-Json).version
$stage = "$build\mcp-package-$([guid]::NewGuid().ToString('N'))\cubays-mcp"
New-Item -ItemType Directory -Force -Path $stage,$out | Out-Null
Copy-Item -LiteralPath "$build\cubays_mcp.dll","$PSScriptRoot\mod.json","$root\LICENSE","$root\LICENSE-EXCEPTION" -Destination $stage
foreach ($file in "server.py","midi_files.py","vocals.py","VOCAL.zh-CN.md","configure.py","requirements.txt","README.md") {
    Copy-Item -LiteralPath "$PSScriptRoot\$file" -Destination $stage
}
Compress-Archive -Path $stage -DestinationPath "$out\cubays-mcp-$version.zip" -Force
& $python "$PSScriptRoot\configure.py" --configs-only --output $out
if ($LASTEXITCODE) { throw "Client configuration generation failed" }
Write-Host "Packaged Cubays MCP $version and local client configuration in $out"
