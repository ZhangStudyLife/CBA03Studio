param(
    [string]$QtBin = 'C:\msys64\mingw64\bin',
    [string]$DmRoot = 'E:\dm-tools\DM_DeviceSDK',
    [string]$Dist,
    [switch]$GsUsb,
    [switch]$Strict
)
$ErrorActionPreference='Stop'
$QtBin = (Resolve-Path -LiteralPath $QtBin).Path
$env:Path="$QtBin;$env:Path"
$strictFlag = if ($Strict) { "ON" } else { "OFF" }
$build=Join-Path $PSScriptRoot 'build/cmake'
$gsFlag='OFF'
if($GsUsb){
    $gsFlag='ON'
    $build=Join-Path $PSScriptRoot 'build/gsusb-cmake'
    if(!$Dist){$Dist=Join-Path $PSScriptRoot 'build/gsusb-dist'}
}
if(!$Dist){$Dist=Join-Path $PSScriptRoot 'dist'}
$dist=$ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Dist)
$channel=if ($GsUsb) { 'CBA03Studio-gsusb' } else { 'CBA03Studio' }
$marker=Join-Path $dist 'studio-channel.txt'
if ((Test-Path -LiteralPath $marker) -and (Get-Content -LiteralPath $marker -Raw).Trim() -cne $channel) {
    throw "Choose a separate output directory for $channel."
}
if($GsUsb -and (Test-Path (Join-Path $dist 'libdm_device.dll'))){throw 'Choose an empty gs_usb output directory.'}
function Check-Result { if($LASTEXITCODE -ne 0){throw "Command failed ($LASTEXITCODE)"} }
cmake -S $PSScriptRoot -B $build -G Ninja "-DCMAKE_CXX_COMPILER=$QtBin/g++.exe" -DCMAKE_BUILD_TYPE=Release "-DDM_ROOT=$DmRoot" "-DSTUDIO_GS_USB=$gsFlag" "-DSTUDIO_STRICT=$strictFlag" -DBUILD_TESTING=ON -DCMAKE_EXPORT_COMPILE_COMMANDS=ON "-DCMAKE_PREFIX_PATH=$(Split-Path $QtBin)"
Check-Result
cmake --build $build --parallel 5
Check-Result
ctest --test-dir $build --no-tests=error --output-on-failure --output-junit (Join-Path $build 'test-results.xml')
Check-Result
cmake --install $build --prefix $dist --strip
Check-Result
# Fusion and XPM are built in. Only these Qt plugins are loaded dynamically on Windows.
$plugins=& "$QtBin/qtpaths.exe" --plugin-dir
Check-Result
$pending=@(Get-Content -LiteralPath "$build/install_manifest.txt" | Where-Object { $_ -match '\.(exe|dll)$' })
foreach ($plugin in 'platforms/qwindows.dll','imageformats/qico.dll','networkinformation/qnetworklistmanager.dll','tls/qschannelbackend.dll') {
    $target=Join-Path $dist $plugin
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $target) | Out-Null
    Copy-Item -LiteralPath (Join-Path $plugins $plugin) -Destination $target
    $pending+=$target
}
Set-Content -LiteralPath (Join-Path $dist 'qt.conf') -Encoding ascii -Value '[Paths]', 'Prefix=.', 'Plugins=.'
# Resolve Qt and its MSYS2 dependencies in batches. CMake's pinned vendor DLLs take precedence.
$seen=[Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
foreach ($file in $pending) { [void]$seen.Add([IO.Path]::GetFileName($file)) }
while ($pending.Count) {
    $imports=& "$QtBin/objdump.exe" -p @pending | Select-String 'DLL Name: (.+)$'
    Check-Result
    $pending=@(foreach ($match in $imports) {
        $name=$match.Matches[0].Groups[1].Value.Trim()
        if (!$seen.Add($name)) { continue }
        $source=Join-Path $QtBin $name
        if (Test-Path -LiteralPath $source -PathType Leaf) {
            $target=Join-Path $dist $name
            Copy-Item -LiteralPath $source -Destination $target
            $target
        }
    })
}
if ($env:CBA03_BUILD_PYTHON) {
    & $env:CBA03_BUILD_PYTHON -B "$PSScriptRoot/packaging/automation_runtime.py" "$dist"
} else {
    py -3.12 -B "$PSScriptRoot/packaging/automation_runtime.py" "$dist"
}
Check-Result
foreach ($name in $seen) {
    if ($name -match '^libicudt[0-9]+\.dll$') {
        & "$dist/runtime/python.exe" -B -s -X utf8 "$PSScriptRoot/packaging/icu_data.py" $QtBin $dist $name
        Check-Result
    }
}
& "$dist/runtime/python.exe" -B -s -X utf8 "$PSScriptRoot/tests/automation_test.py" "$dist" "$build/tests/CBA03Link.exe"
Check-Result
Write-Output "$dist/CBA03Studio.exe"
