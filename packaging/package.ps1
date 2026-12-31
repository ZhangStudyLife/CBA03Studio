param(
    [string]$Iscc = 'ISCC.exe',
    [string]$Dist = (Join-Path $PSScriptRoot '../dist'),
    [string]$Output = (Join-Path $PSScriptRoot '../out'),
    [switch]$GsUsb
)
$ErrorActionPreference = 'Stop'
$version = (Get-Content -Raw (Join-Path $PSScriptRoot '../VERSION')).Trim()
$distPath = (Resolve-Path -LiteralPath $Dist).Path
$required = @('CBA03Studio.exe','CBA03Link.exe','CBA03Apply.exe','libusb-1.0.dll','qt.conf')
$required += @('Qt6Widgets.dll','Qt6Network.dll','platforms/qwindows.dll','imageformats/qico.dll','tls/qschannelbackend.dll')
$required += @('runtime/python312.dll','runtime/python.exe','runtime/python312._pth','automation/cba03studio/__main__.py')
$required += @('automation/cba03studio/firmware.py', 'automation/schema.json')
$required += @('runtime/pillow-imagemath-source.zip', 'runtime/Lib/site-packages/PIL/_imagingmath.cp312-win_amd64.pyd')
$releaseName = 'CBA03Studio'
if ($GsUsb) {
    $releaseName = 'CBA03Studio-gsusb'
    $required += @('LICENSE','THIRD_PARTY_LICENSES.md','licenses/gsusb-canfd.txt','licenses/inno-setup.txt')
    if (Test-Path -LiteralPath (Join-Path $distPath 'libdm_device.dll')) {
        throw 'The gs_usb release cannot contain the Damiao SDK.'
    }
} else {
    $required += @('libdm_device.dll','LICENSE','THIRD_PARTY_LICENSES.md','licenses/libusb.txt','licenses/inno-setup.txt')
}
foreach ($name in $required) {
    if (!(Test-Path -LiteralPath (Join-Path $distPath $name) -PathType Leaf)) { throw "Missing release file: $name" }
}
$channel = Join-Path $distPath 'studio-channel.txt'
if (!(Test-Path -LiteralPath $channel -PathType Leaf) -or (Get-Content -LiteralPath $channel -Raw).Trim() -cne $releaseName) {
    throw "The build directory must contain the $releaseName channel marker."
}
foreach ($name in 'CBA03Studio.exe','CBA03Link.exe','CBA03Apply.exe') {
    if ((Get-Item -LiteralPath (Join-Path $distPath $name)).VersionInfo.ProductVersion -ne $version) {
        throw "$name ProductVersion differs from VERSION."
    }
}

$outputPath = (New-Item -ItemType Directory -Force $Output).FullName
$isccPath = (Get-Command $Iscc -CommandType Application).Source
$compilerOptions = @('/Q')
if ($GsUsb) { $compilerOptions += '/DGsUsb' }
# A dependency may return in a newer build. Never retire a file supplied by this installer.
$inventory = Join-Path $outputPath "retired-$([guid]::NewGuid()).tmp"
try {
    $retired = foreach ($line in Get-Content -LiteralPath (Join-Path $PSScriptRoot 'legacy-1.1.sha256')) {
        if ($line -cnotmatch '^[a-f0-9]{64}  [A-Za-z0-9_][A-Za-z0-9_.\\-]*$' -or $line.Contains('..')) {
            throw "Invalid legacy inventory entry: $line"
        }
        if (!(Test-Path -LiteralPath (Join-Path $distPath $line.Substring(66)))) { $line }
    }
    [IO.File]::WriteAllLines($inventory, [string[]]@($retired))
    & $isccPath "/DStudioVersion=$version" "/DDistPath=$distPath" "/DOutputPath=$outputPath" "/DLegacyList=$inventory" @compilerOptions (Join-Path $PSScriptRoot 'studio.iss')
    if ($LASTEXITCODE -ne 0) { throw "ISCC failed: $LASTEXITCODE" }
} finally {
    if (Test-Path -LiteralPath $inventory) { Remove-Item -LiteralPath $inventory }
}
$stem = "$releaseName-v$version-windows-x64"
Get-Item -LiteralPath (Join-Path $outputPath "$stem.exe") | Select-Object -ExpandProperty FullName
if ($GsUsb) {
    $zip = Join-Path $outputPath "$stem-portable.zip"
    $temporaryZip = "$zip.$([guid]::NewGuid()).tmp"
    try {
        [IO.Compression.ZipFile]::CreateFromDirectory($distPath, $temporaryZip)
        Move-Item -LiteralPath $temporaryZip -Destination $zip -Force
    } finally {
        if (Test-Path -LiteralPath $temporaryZip) { Remove-Item -LiteralPath $temporaryZip }
    }
    Get-Item -LiteralPath $zip | Select-Object -ExpandProperty FullName
}
