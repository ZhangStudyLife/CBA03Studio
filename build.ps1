param(
    [string]$QtBin = 'C:\msys64\mingw64\bin',
    [string]$DmRoot = 'E:\dm-tools\DM_DeviceSDK',
    [string]$Dist,
    [switch]$GsUsb = $true,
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
$dist=[IO.Path]::GetFullPath($Dist)
if($GsUsb -and (Test-Path (Join-Path $dist 'libdm_device.dll'))){throw 'Choose an empty gs_usb output directory.'}
function Check-Result { if($LASTEXITCODE -ne 0){throw "Command failed ($LASTEXITCODE)"} }
cmake -S $PSScriptRoot -B $build -G Ninja "-DCMAKE_CXX_COMPILER=$QtBin/g++.exe" -DCMAKE_BUILD_TYPE=Release "-DDM_ROOT=$DmRoot" "-DSTUDIO_GS_USB=$gsFlag" "-DSTUDIO_STRICT=$strictFlag" -DCMAKE_EXPORT_COMPILE_COMMANDS=ON "-DCMAKE_PREFIX_PATH=$(Split-Path $QtBin)"
Check-Result
cmake --build $build --parallel 5
Check-Result
ctest --test-dir $build --output-on-failure
Check-Result
cmake --install $build --prefix $dist
Check-Result
windeployqt --release --no-translations --no-opengl-sw --no-system-d3d-compiler --no-system-dxc-compiler --no-patchqt --no-compiler-runtime "$dist/CBA03Studio.exe"
Check-Result
Set-Content -LiteralPath (Join-Path $dist 'qt.conf') -Encoding ascii -Value '[Paths]', 'Prefix=.', 'Plugins=.'
# Qt from MSYS2 also needs ICU, compression and font libraries. Follow the actual PE imports.
$queue=[Collections.Generic.Queue[string]]::new()
Get-ChildItem $dist -File -Recurse | Where-Object Extension -in '.dll','.exe' | ForEach-Object {$queue.Enqueue($_.FullName)}
$seen=[Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
while($queue.Count){
    $file=$queue.Dequeue()
    if(!$seen.Add($file)){continue}
    $imports=& "$QtBin/objdump.exe" -p $file | Select-String 'DLL Name: (.+)$'
    Check-Result
    foreach($match in $imports){
        $name=$match.Matches[0].Groups[1].Value.Trim()
        $target=Join-Path $dist $name
        $source=Join-Path $QtBin $name
        if(!(Test-Path -LiteralPath $target) -and (Test-Path -LiteralPath $source)){
            Copy-Item -LiteralPath $source -Destination $target
            $queue.Enqueue($target)
        }
    }
}
Write-Output "$dist/CBA03Studio.exe"
