param(
    [string]$Iscc = 'ISCC.exe',
    [string]$Dist = (Join-Path $PSScriptRoot '../dist'),
    [string]$Output = (Join-Path $PSScriptRoot '../out')
)
$ErrorActionPreference = 'Stop'
$version = (Get-Content -Raw (Join-Path $PSScriptRoot '../VERSION')).Trim()
$distPath = (Resolve-Path -LiteralPath $Dist).Path
foreach ($name in 'CBA03Studio.exe','CBA03Link.exe','CBA03Apply.exe','Qt6Widgets.dll','platforms/qwindows.dll','libusb-1.0.dll') {
    if (!(Test-Path -LiteralPath (Join-Path $distPath $name))) { throw "Missing runtime file: $name" }
}
if ((Get-Item (Join-Path $distPath 'CBA03Studio.exe')).VersionInfo.ProductVersion -ne $version) {
    throw 'The built application version differs from VERSION.'
}
$outputPath = (New-Item -ItemType Directory -Force $Output).FullName
& $Iscc /Qp "/DStudioVersion=$version" "/DDistPath=$distPath" "/DOutputPath=$outputPath" (Join-Path $PSScriptRoot 'studio.iss')
if ($LASTEXITCODE -ne 0) { throw "ISCC failed: $LASTEXITCODE" }
Get-Item -LiteralPath (Join-Path $outputPath "CBA03Studio-v$version-windows-x64.exe") | Select-Object -ExpandProperty FullName
