# Downloads the WDK and SDK NuGet packages that build.ps1 needs (about 320 MB).
param([string]$Packages = "$PSScriptRoot\..\packages")
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
Add-Type -AssemblyName System.IO.Compression.FileSystem

$version = '10.0.28000.3231'
$Packages = (New-Item -ItemType Directory -Force -Path $Packages).FullName
foreach ($id in 'microsoft.windows.wdk.x64', 'microsoft.windows.sdk.cpp', 'microsoft.windows.sdk.cpp.x64') {
    $name = "$id.$version"
    $target = "$Packages\$name"
    if (Test-Path -LiteralPath "$target\c") { "$name is already here"; continue }
    $file = "$target.nupkg"
    "Downloading $name"
    Invoke-WebRequest "https://api.nuget.org/v3-flatcontainer/$id/$version/$name.nupkg" -OutFile $file -UseBasicParsing
    if (Test-Path -LiteralPath $target) { Remove-Item -LiteralPath $target -Recurse -Force }
    [IO.Compression.ZipFile]::ExtractToDirectory($file, $target)
    Remove-Item -LiteralPath $file
}
