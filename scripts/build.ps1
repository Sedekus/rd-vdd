# Builds the unsigned driver package, the tests and the example. Does not sign or install anything.
param(
    [ValidateSet('x64','arm64')][string]$Arch = 'x64',
    [string]$ArmPackages,
    [string]$ArmTools,
    [string]$Packages = "$PSScriptRoot\..\packages",
    [string]$Output = "$PSScriptRoot\..\out"
)
$ErrorActionPreference = 'Stop'
if (!(Test-Path -LiteralPath $Packages)) { throw "Run scripts\get-packages.ps1 first" }
$Packages = (Resolve-Path -LiteralPath $Packages).Path
$Output = [IO.Path]::GetFullPath($ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Output))
if ((Test-Path -LiteralPath $Output) -and (Get-ChildItem -Force -LiteralPath $Output)) {
    throw "The output folder must be empty: $Output"
}
$root = (Resolve-Path "$PSScriptRoot\..").Path
$src = "$root\src"
# InfVerif accepts an INF without this policy, but the device then fails to start under IndirectKmd (0xC0000182).
if (!(Select-String -LiteralPath "$src\rd_vdd.inf" -Pattern '^UmdfKernelModeClientPolicy\s*=\s*AllowKernelModeClients' -Quiet)) {
    throw "rd_vdd.inf must allow kernel mode clients"
}
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (!(Test-Path -LiteralPath $vswhere)) { throw "Visual Studio Build Tools with the C++ workload are required" }
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) { throw "MSVC x64 is required" }
$vc = (Get-ChildItem "$vs\VC\Tools\MSVC" -Directory | Sort-Object Name -Descending | Select-Object -First 1).FullName
$version = '10.0.28000.3231'
$kit = '10.0.28000.0'
$wdk = "$Packages\microsoft.windows.wdk.x64.$version\c"
$sdk = "$Packages\microsoft.windows.sdk.cpp.$version\c\Include\$kit"
$tools = $vc
$platform = $Packages
$driverKit = $wdk
$os = '10_X64'
if ($Arch -eq 'arm64') {
    if ($ArmTools) { $tools = (Resolve-Path -LiteralPath $ArmTools).Path }
    if ($ArmPackages) { $platform = (Resolve-Path -LiteralPath $ArmPackages).Path }
    $driverKit = "$platform\microsoft.windows.wdk.arm64.$version\c"
    $os = '10_RS3_ARM64'
}
$lib = "$platform\microsoft.windows.sdk.cpp.$Arch.$version\c"
$pkg = "$Output\package"
New-Item -ItemType Directory -Path $pkg -Force | Out-Null
$old = $env:INCLUDE, $env:LIB, $env:TEMP, $env:TMP, $env:PATH
function Invoke-Tool([string]$exe) {
    & $exe @args
    if ($LASTEXITCODE -ne 0) { throw "$exe failed ($LASTEXITCODE)" }
}
Push-Location -LiteralPath $Output
try {
    $env:TEMP = $env:TMP = $Output
    $env:PATH = "$tools\bin\Hostx64\$Arch;$wdk\bin\$kit\x86;$env:PATH"
    $env:INCLUDE = "$vc\include;$sdk\ucrt;$sdk\um;$sdk\shared;$sdk\winrt;$wdk\Include\wdf\umdf\2.25;$wdk\Include\$kit\um\iddcx\1.10;$wdk\Include\$kit\um;$wdk\Include\$kit\shared"
    $env:LIB = "$tools\lib\$Arch;$lib\um\$Arch;$lib\ucrt\$Arch;$driverKit\Lib\wdf\umdf\$Arch\2.25;$driverKit\Lib\$kit\um\$Arch\iddcx\1.10"
    $flags = '/nologo', '/std:c++17', '/EHsc', '/O2', '/MT', '/DNDEBUG', '/guard:cf', '/utf-8'
    Invoke-Tool cl.exe @flags "$src\tests.cpp"
    if ($Arch -eq 'x64') { Invoke-Tool "$Output\tests.exe" }
    Invoke-Tool cl.exe @flags "/I$src" "$root\examples\vddctl.cpp" /link setupapi.lib user32.lib advapi32.lib ole32.lib dxgi.lib
    Invoke-Tool cl.exe @flags /LD /DUMDF_DRIVER /DUMDF_VERSION_MAJOR=2 /DUMDF_VERSION_MINOR=25 /DIDDCX_VERSION_MAJOR=1 /DIDDCX_VERSION_MINOR=10 /DIDDCX_MINIMUM_VERSION_REQUIRED=4 /DUNICODE /D_UNICODE "$src\Driver.cpp" /link /out:package\rd_vdd.dll /implib:rd_vdd.lib "/machine:$Arch" /guard:cf /Brepro ntdll.lib WdfDriverStubUm.lib IddCxStub.lib OneCoreUAP.lib avrt.lib advapi32.lib dxgi.lib d3d11.lib gdi32.lib
    Copy-Item -LiteralPath "$src\rd_vdd.inf" -Destination $pkg
    Invoke-Tool "$wdk\tools\$kit\x64\infverif.exe" /v "$pkg\rd_vdd.inf"
    Invoke-Tool "$wdk\bin\$kit\x86\Inf2Cat.exe" "/driver:$pkg" "/os:$os"
    # install.ps1 creates the device node with this WDK tool.
    Copy-Item -LiteralPath "$wdk\tools\$kit\x64\devgen.exe" -Destination $Output
    foreach ($ext in 'dll', 'inf', 'cat') {
        $hash = Get-FileHash -LiteralPath "$pkg\rd_vdd.$ext" -Algorithm SHA256
        Write-Output "SHA256 $($hash.Hash) rd_vdd.$ext"
    }
} finally {
    Pop-Location
    $env:INCLUDE, $env:LIB, $env:TEMP, $env:TMP, $env:PATH = $old
}
