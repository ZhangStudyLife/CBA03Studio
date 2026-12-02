param(
    [string]$Iscc = 'ISCC.exe',
    [string]$Dist = (Join-Path $PSScriptRoot '../dist'),
    [string]$Output = (Join-Path $PSScriptRoot '../out'),
    [switch]$GsUsb
)
$ErrorActionPreference = 'Stop'
$version = (Get-Content -Raw (Join-Path $PSScriptRoot '../VERSION')).Trim()
$distPath = (Resolve-Path -LiteralPath $Dist).Path
$required = @('CBA03Studio.exe','CBA03Link.exe','CBA03Apply.exe','Qt6Widgets.dll','platforms/qwindows.dll','libusb-1.0.dll')
$required += @('runtime/python312.dll','runtime/python.exe','automation/cba03studio/__main__.py')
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
[string[]]$compilerOptions = if ($GsUsb) { @('/DGsUsb') } else { @('/Qp') }
& $isccPath "/DStudioVersion=$version" "/DDistPath=$distPath" "/DOutputPath=$outputPath" @compilerOptions (Join-Path $PSScriptRoot 'studio.iss') |
    Tee-Object -Variable compilerLog
if ($LASTEXITCODE -ne 0) { throw "ISCC failed: $LASTEXITCODE" }
if ($GsUsb -and !($compilerLog -match '^Compiler engine version: .*\b6\.7\.4\b')) {
    throw 'The package was not built by the Inno Setup 6.7.4 compiler engine.'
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
