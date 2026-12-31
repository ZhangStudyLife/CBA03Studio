param(
    [Parameter(Mandatory)][string]$Artifacts,
    [switch]$Signed,
    [switch]$Factory,
    [string]$OtherSetup
)
$ErrorActionPreference = 'Stop'
$version = (Get-Content -Raw (Join-Path $PSScriptRoot '../VERSION')).Trim()
$channel = if ($Factory) { "CBA03Studio" } else { "CBA03Studio-gsusb" }
$stem = "$channel-v$version-windows-x64"
$setup = (Resolve-Path -LiteralPath (Join-Path $Artifacts "$stem.exe")).Path
if (!$Factory) { $zip = (Resolve-Path -LiteralPath (Join-Path $Artifacts "$stem-portable.zip")).Path }
if ($OtherSetup) { $OtherSetup = (Resolve-Path -LiteralPath $OtherSetup).Path }
$root = New-Item -ItemType Directory (Join-Path $env:TEMP ('cba03-smoke-' + [guid]::NewGuid()))
$originalPath = $env:Path

function Invoke-CheckedProcess($File, $Arguments, $Expected = 0) {
    $options = @{
        FilePath = $File
        WorkingDirectory = (Split-Path -Parent $File)
        WindowStyle = 'Hidden'
        PassThru = $true
    }
    if ($Arguments) { $options.ArgumentList = $Arguments }
    $process = Start-Process @options
    if (!$process.WaitForExit(60000)) {
        $process.Kill()
        throw "$File timed out."
    }
    if ($process.ExitCode -ne $Expected) { throw "$File exited with $($process.ExitCode), expected $Expected." }
}

function Check-Metadata($File) {
    $metadata = (Get-Item -LiteralPath $File).VersionInfo
    # Inno Setup pads these strings to the size reserved in its loader resource.
    $productName = ([string]$metadata.ProductName).TrimEnd()
    $productVersion = ([string]$metadata.ProductVersion).TrimEnd()
    if ($productName -cne 'CBA03 Studio' -or $productVersion -cne $version) {
        throw "Unexpected metadata in ${File}: product '$productName', version '$productVersion'."
    }
    if ($Signed) {
        $auth = Get-AuthenticodeSignature -LiteralPath $File
        if ($auth.Status -ne 'Valid' -or !$auth.TimeStamperCertificate -or
            $auth.SignerCertificate.Subject -notmatch '(^|,\s*)CN=SignPath Foundation(?:,|$)') {
            throw "Expected a valid timestamped SignPath Foundation signature in $File."
        }
    }
}

function Test-Payload($Path) {
    foreach ($file in 'CBA03Studio.exe','CBA03Link.exe','CBA03Apply.exe') {
        Check-Metadata (Join-Path $Path $file)
    }
    $required = @('studio-channel.txt','platforms/qwindows.dll','imageformats/qico.dll','tls/qschannelbackend.dll','libusb-1.0.dll','qt.conf')
    $required += @('LICENSE','THIRD_PARTY_LICENSES.md','licenses/MSYS2-packages.txt','licenses/inno-setup.txt')
    if ($Factory) { $required += 'licenses/libusb.txt' } else { $required += 'licenses/gsusb-canfd.txt' }
    foreach ($file in $required) {
        if (!(Test-Path -LiteralPath (Join-Path $Path $file) -PathType Leaf)) { throw "$Path is missing $file." }
    }
    if ((Get-Content -LiteralPath (Join-Path $Path 'studio-channel.txt') -Raw).Trim() -cne $channel) {
        throw 'Wrong installed channel.'
    }
    if ((Test-Path -LiteralPath (Join-Path $Path 'libdm_device.dll')) -ne [bool]$Factory) {
        throw 'Unexpected Damiao runtime state.'
    }
    Invoke-CheckedProcess (Join-Path $Path 'CBA03Studio.exe') '--self-test -platform windows'
    $contract = & (Join-Path $Path 'CBA03Studio.exe') schema | ConvertFrom-Json
    $expectedRmc = ((Select-String -LiteralPath (Join-Path $Path 'automation/requirements.txt') -Pattern '^robotmc==').Line -split '==')[1]
    if ($LASTEXITCODE -or $contract.api_version -ne 1 -or !$contract.commands.bench -or !$contract.commands.firmware -or
        $contract.studio_version -cne $version -or $contract.rmc_version -cne $expectedRmc) {
        throw 'Installed Studio did not provide the automation contract.'
    }
    $metadata = @(Get-ChildItem -LiteralPath "$Path/runtime/Lib/site-packages" -Directory -Filter 'robotmc-*.dist-info')
    if ($metadata.Count -ne 1 -or $metadata[0].Name -cne "robotmc-$($contract.rmc_version).dist-info") {
        throw 'Installed robotmc metadata does not match the loaded SDK.'
    }
    Invoke-CheckedProcess (Join-Path $Path 'CBA03Link.exe') $null 2
    Invoke-CheckedProcess (Join-Path $Path 'CBA03Apply.exe') $null 2
}

function Test-CrossChannel($Installer, $Directory, $InstallFlags) {
    $app = Join-Path $Directory 'CBA03Studio.exe'
    $before = (Get-FileHash -LiteralPath $app).Hash
    Invoke-CheckedProcess $Installer "$InstallFlags /DIR=""$Directory""" 7
    if ((Get-FileHash -LiteralPath $app).Hash -cne $before) {
        throw 'Cross-channel install modified the application.'
    }
}

$install = Join-Path $root.FullName 'Install Folder'
$portable = Join-Path $root.FullName 'Portable Folder'
$flags = '/VERYSILENT /SUPPRESSMSGBOXES /SP- /NORESTART /NOCLOSEAPPLICATIONS'
try {
    $env:Path = "$env:SystemRoot\System32;$env:SystemRoot"
    Check-Metadata $setup
    Invoke-CheckedProcess $setup "$flags /DIR=""$install"""
    Test-Payload $install
    if (!(Test-Path -LiteralPath (Join-Path $install 'unins000.exe'))) { throw 'Installed copy has no uninstaller.' }

    if ($OtherSetup) { Test-CrossChannel $OtherSetup $install $flags }
    Remove-Item -LiteralPath (Join-Path $install 'CBA03Apply.exe')
    # Model the 1.1.x runtime. Only the unmodified, previously empty file may be removed.
    Set-Content -LiteralPath (Join-Path $install 'runtime/studio-runtime.txt') -Value '07a5c222e4667398' -Encoding ascii -NoNewline
    $legacyTests = (New-Item -ItemType Directory -Path (Join-Path $install 'runtime/Lib/site-packages/numpy/tests') -Force).FullName
    [IO.File]::WriteAllText("$legacyTests/__init__.py", '')
    [IO.File]::WriteAllText("$legacyTests/test_configtool.py", 'modified')
    [IO.File]::WriteAllText("$legacyTests/local.py", 'user')
    $legacyMetadata = Join-Path $install 'runtime/Lib/site-packages/robotmc-0.2.2.dist-info'
    if (!(Test-Path -LiteralPath $legacyMetadata)) {
        New-Item -ItemType Directory -Path "$legacyMetadata/licenses" -Force | Out-Null
        [IO.File]::WriteAllText("$legacyMetadata/REQUESTED", '')
    }
    Invoke-CheckedProcess $setup "$flags /DIR=""$install"""
    if ((Test-Path -LiteralPath "$legacyTests/__init__.py") -or
        [IO.File]::ReadAllText("$legacyTests/test_configtool.py") -cne 'modified' -or
        [IO.File]::ReadAllText("$legacyTests/local.py") -cne 'user') {
        throw 'Unexpected legacy runtime cleanup.'
    }
    Test-Payload $install

    $portableFlags = "$flags /PORTABLE=1"
    if ($Factory) {
        Invoke-CheckedProcess $setup "$portableFlags /DIR=""$portable"""
    } else {
        Expand-Archive -LiteralPath $zip -DestinationPath $portable
    }
    Test-Payload $portable
    # Emulate pre-marker copies while keeping their application and runtime in place.
    Remove-Item -LiteralPath (Join-Path $portable 'studio-channel.txt')
    if ($OtherSetup) {
        Test-CrossChannel $OtherSetup $portable $portableFlags
        $otherDir = Join-Path $root.FullName 'Other Channel'
        Invoke-CheckedProcess $OtherSetup "$portableFlags /DIR=""$otherDir"""
        Test-CrossChannel $setup $otherDir $portableFlags

        # Keep the opposite installation marker and use an inert process as the restart target.
        $otherApp = Join-Path $otherDir 'CBA03Studio.exe'
        $apply = Join-Path $portable 'CBA03Apply.exe'
        Copy-Item -LiteralPath $apply -Destination $otherApp -Force
        $renamedSetup = Join-Path $root.FullName "$stem.exe"
        Copy-Item -LiteralPath $OtherSetup -Destination $renamedSetup
        $parent = Start-Process -FilePath $apply -WindowStyle Hidden -Wait -PassThru
        $otherHash = (Get-FileHash -LiteralPath $renamedSetup -Algorithm SHA256).Hash
        Invoke-CheckedProcess $apply "$($parent.Id) ""$otherApp"" ""$renamedSetup"" $otherHash" 4
    }
    Remove-Item -LiteralPath (Join-Path $portable 'CBA03Apply.exe')
    $apply = Join-Path $install 'CBA03Apply.exe'
    $app = Join-Path $portable 'CBA03Studio.exe'
    $staged = Join-Path $root.FullName "$stem-update.exe"
    Copy-Item -LiteralPath $setup -Destination $staged
    $parent = Start-Process -FilePath $apply -WindowStyle Hidden -Wait -PassThru
    $hash = (Get-FileHash -LiteralPath $staged -Algorithm SHA256).Hash
    # Only the digest differs. Keep a valid same-channel version resource and an inert restart target.
    $rejectedApp = Join-Path $root.FullName 'CBA03Studio.exe'
    Copy-Item -LiteralPath $apply -Destination $rejectedApp
    Invoke-CheckedProcess $apply "$($parent.Id) ""$rejectedApp"" ""$staged"" $('0' * 64)" 4
    if (!(Test-Path -LiteralPath $staged)) { throw 'Installer with the wrong digest was consumed.' }
    try {
        Invoke-CheckedProcess $apply "$($parent.Id) ""$app"" ""$staged"" $hash"
    } finally {
        Get-Process CBA03Studio -ErrorAction SilentlyContinue |
            Where-Object Path -eq $app | Stop-Process
    }
    Test-Payload $portable
    if (Test-Path -LiteralPath (Join-Path $portable 'unins000.exe')) { throw 'Portable update registered an uninstaller.' }
} finally {
    $env:Path = $originalPath
    $uninstaller = Join-Path $install 'unins000.exe'
    if (Test-Path -LiteralPath $uninstaller) {
        Invoke-CheckedProcess $uninstaller '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART'
    }
}
Write-Output "Windows install and portable in-place updates verified for $channel v$version."
if ($OtherSetup) { Write-Output 'Both installers rejected the other channel; the updater also rejected a renamed opposite installer.' }
