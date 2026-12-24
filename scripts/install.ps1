# Signs the package with a one-off certificate, trusts it on this PC and installs the driver.
# Changes the machine certificate stores: read docs/INSTALL.md first. Undo with uninstall.ps1.
#Requires -RunAsAdministrator
param([string]$Output = "$PSScriptRoot\..\out")
$ErrorActionPreference = 'Stop'
$Output = (Resolve-Path -LiteralPath $Output).Path
$pkg = "$Output\package"
$hw = 'Root\ReachRD\VDD'
$subject = 'CN=rd-vdd local build'
foreach ($f in "$pkg\rd_vdd.dll", "$pkg\rd_vdd.inf", "$pkg\rd_vdd.cat", "$Output\devgen.exe") {
    if (!(Test-Path -LiteralPath $f)) { throw "Missing $f, run scripts\build.ps1 first" }
}

$cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject $subject -CertStoreLocation Cert:\LocalMachine\My `
    -NotAfter (Get-Date).AddYears(5) -HashAlgorithm SHA256 -KeyExportPolicy NonExportable
try {
    $sign = Set-AuthenticodeSignature -FilePath "$pkg\rd_vdd.cat" -Certificate $cert -HashAlgorithm SHA256
    if (!$sign.SignerCertificate) { throw "Signing failed: $($sign.StatusMessage)" }
    $cer = "$Output\rd-vdd.cer"
    Export-Certificate -Cert $cert -FilePath $cer | Out-Null
    foreach ($store in 'Root', 'TrustedPublisher') {
        Import-Certificate -FilePath $cer -CertStoreLocation "Cert:\LocalMachine\$store" | Out-Null
    }
} finally {
    # Nothing else can ever be signed with this certificate once its key is gone.
    Remove-Item -LiteralPath "Cert:\LocalMachine\My\$($cert.Thumbprint)" -DeleteKey
}
# New-SelfSignedCertificate also leaves a copy of the certificate in the intermediate store.
Get-ChildItem Cert:\LocalMachine\CA | Where-Object Thumbprint -eq $cert.Thumbprint | Remove-Item

if (!(Get-PnpDevice | Where-Object { $_.HardwareID -contains $hw })) {
    & "$Output\devgen.exe" /add /bus ROOT /hardwareid $hw
    if ($LASTEXITCODE -ne 0) { throw "devgen failed ($LASTEXITCODE)" }
}
pnputil /add-driver "$pkg\rd_vdd.inf" /install
# 259: this version is already in use. 3010: restart Windows to finish.
$code = $LASTEXITCODE
if ($code -notin 0, 259, 3010) { throw "pnputil failed ($code)" }

Start-Sleep 3
Get-PnpDevice | Where-Object { $_.HardwareID -contains $hw } | Format-List FriendlyName, Status, Problem, InstanceId
if ($code -eq 3010) { 'Restart Windows to finish the installation.' }
