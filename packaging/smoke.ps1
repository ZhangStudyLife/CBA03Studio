param(
    [Parameter(Mandatory)][string]$Artifacts,
    [switch]$Signed
)
$ErrorActionPreference = 'Stop'
$version = (Get-Content -Raw (Join-Path $PSScriptRoot '../VERSION')).Trim()
$stem = "CBA03Studio-gsusb-v$version-windows-x64"
$setup = (Resolve-Path -LiteralPath (Join-Path $Artifacts "$stem.exe")).Path
$zip = (Resolve-Path -LiteralPath (Join-Path $Artifacts "$stem-portable.zip")).Path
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
    foreach ($file in 'LICENSE','THIRD_PARTY_LICENSES.md','licenses/MSYS2-packages.txt','licenses/gsusb-canfd.txt','licenses/inno-setup.txt','platforms/qwindows.dll','libusb-1.0.dll','qt.conf') {
        if (!(Test-Path -LiteralPath (Join-Path $Path $file) -PathType Leaf)) { throw "$Path is missing $file." }
    }
    if (Test-Path -LiteralPath (Join-Path $Path 'libdm_device.dll')) { throw 'Unexpected Damiao runtime.' }
    Invoke-CheckedProcess (Join-Path $Path 'CBA03Studio.exe') '--self-test -platform windows'
    Invoke-CheckedProcess (Join-Path $Path 'CBA03Link.exe') $null 2
    Invoke-CheckedProcess (Join-Path $Path 'CBA03Apply.exe') $null 2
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

    Expand-Archive -LiteralPath $zip -DestinationPath $portable
    Test-Payload $portable
    Remove-Item -LiteralPath (Join-Path $portable 'CBA03Studio.exe')
    Invoke-CheckedProcess $setup "$flags /PORTABLE=1 /DIR=""$portable"""
    Test-Payload $portable
    if (Test-Path -LiteralPath (Join-Path $portable 'unins000.exe')) { throw 'Portable update registered an uninstaller.' }
} finally {
    $env:Path = $originalPath
    $uninstaller = Join-Path $install 'unins000.exe'
    if (Test-Path -LiteralPath $uninstaller) {
        Invoke-CheckedProcess $uninstaller '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART'
    }
}
Write-Output "Windows install, portable launch and portable update verified for v$version."
