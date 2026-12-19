# Build with scripts/build.ps1 first. Test only in a fresh workspace directory.
param([string]$CubaseDir = "$env:ProgramFiles\Steinberg\Cubase 15", [string]$Iscc = "")
$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot -Parent
$hostExe = Join-Path $CubaseDir "Cubase15.exe"
if (-not (Test-Path -LiteralPath $hostExe)) { throw "Missing $hostExe" }
$work = Join-Path $root ("build\installer-check-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path "$work\wrong" | Out-Null
& "$PSScriptRoot\build-installer.ps1" -TestBuild -Iscc $Iscc
$version = (Select-String -Path "$root\CMakeLists.txt" -Pattern 'project\(Cubays\s+VERSION\s+([0-9.]+)').Matches[0].Groups[1].Value
$setup = "$PSScriptRoot\out\Cubays-Setup-$version-cubase15-preview-test.exe"
$quiet = "/VERYSILENT /SUPPRESSMSGBOXES /NORESTART"

function Start-CubaysTestSetup([string]$folder, [string]$logName) {
    $arguments = "$quiet /CURRENTUSER /DIR=""$work\app"" /SHAREDDIR=""$work\shared"" " +
        "/DATADIR=""$work\data"" /LOCALDIR=""$work\local"" /CUBASEDIR=""$folder"" /LOG=""$work\$logName.log"""
    $p = Start-Process -FilePath $setup -ArgumentList $arguments -WindowStyle Hidden -Wait -PassThru
    return $p.ExitCode
}

# Only the name matches. Setup must reject it before installing any components.
Copy-Item -LiteralPath "$root\dist\SharedComponents\Cubays.dll" -Destination "$work\wrong\Cubase15.exe"
if ((Start-CubaysTestSetup "$work\wrong" "reject") -eq 0 -or
    -not (Select-String -LiteralPath "$work\reject.log" -SimpleMatch "requires the exact Windows x64 build" -Quiet) -or
    (Test-Path "$work\shared\Cubays.dll") -or (Test-Path "$work\data\runtime")) {
    throw "Unexpected install with the wrong image under $work"
}
if ((Start-CubaysTestSetup $CubaseDir "install") -ne 0) { throw "See $work\install.log" }
foreach ($file in "SharedComponents\Cubays.dll", "runtime\CubaysCore.dll", "runtime\ui\ui.dll") {
    $target = if ($file.StartsWith("runtime")) { "$work\data\$file" } else { "$work\shared\Cubays.dll" }
    if ((Get-FileHash $target).Hash -ne (Get-FileHash "$root\dist\$file").Hash) { throw "Mismatch for $target" }
}
# Verify the uninstaller will read only the test destinations before running it.
$record = Get-Content -LiteralPath "$work\app\cubays-paths.ini"
foreach ($entry in "shared=$work\shared", "data=$work\data", "local=$work\local") {
    if ($record -notcontains $entry) { throw "Unexpected uninstall path in $work" }
}
Set-Content -LiteralPath "$work\data\keep.txt" -Value "test"
$p = Start-Process -FilePath "$work\app\unins000.exe" -ArgumentList $quiet -WindowStyle Hidden -Wait -PassThru
if ($p.ExitCode -or (Test-Path "$work\shared\Cubays.dll") -or (Test-Path "$work\data\runtime") -or
    -not (Test-Path "$work\data\keep.txt")) { throw "Uninstall failed in $work" }
Write-Host "Wrong image rejected, runtime hashes matched, uninstall preserved test data in $work"
