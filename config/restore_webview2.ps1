$ErrorActionPreference='Stop'
function Get-DependencyDigest([string]$filePath) {
  $stream=[System.IO.File]::OpenRead($filePath)
  $sha=[System.Security.Cryptography.SHA256]::Create()
  try { return [BitConverter]::ToString($sha.ComputeHash($stream)).Replace('-','') }
  finally { $sha.Dispose(); $stream.Dispose() }
}
$version='1.0.4370.26'
$hash='1C0DACAC84B70109B3FD42F90C53A0BA942ABC3A87590D7A4E0CCD86E4A06CF4'
$files=@{
  'build/native/include/WebView2.h' = @('WebView2.h','4E47763725F507235E8A12F35B9F41D7E348586153414C39FC1E9108875C181F')
  'build/native/x64/WebView2LoaderStatic.lib' = @('WebView2LoaderStatic.lib','4548E52F78E651651B96B42640B1C75C22E66568C7AC2966BDDDA2BE9D23E45E')
  'LICENSE.txt' = @('WebView2.LICENSE.txt','0AF8F1B807512AAE39C2AC1AA4D0CAE65CABECB6FD554B8439A5162A0D6ECA55')
  'NOTICE.txt' = @('WebView2.NOTICE.txt','106423785C5B7EBA0A8E61D1837F2132E9C828E20AD530F565D981C1DF60DD90')
}
$sdk=Join-Path $PSScriptRoot 'sdk'
$missing=@()
foreach ($entry in $files.Keys) {
  $path=Join-Path $sdk $files[$entry][0]
  if (!(Test-Path -LiteralPath $path)) { $missing+=$entry }
  elseif ((Get-DependencyDigest $path) -ne $files[$entry][1]) {
    throw "Unexpected file at $path. Move it aside before restoring WebView2."
  }
}
if (!$missing.Count) {return}
Add-Type -AssemblyName System.IO.Compression.FileSystem
$package=Join-Path $PSScriptRoot "build\Microsoft.Web.WebView2.$version.nupkg"
if (!(Test-Path -LiteralPath $package) -or (Get-DependencyDigest $package) -ne $hash) {
  $url="https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/$version/microsoft.web.webview2.$version.nupkg"
  Invoke-WebRequest -UseBasicParsing -Uri $url -OutFile $package
}
if ((Get-DependencyDigest $package) -ne $hash){throw 'WebView2 NuGet SHA-256 mismatch.'}
$zip=[IO.Compression.ZipFile]::OpenRead($package)
try {
  foreach($entry in $missing) {
    $file=Join-Path $sdk $files[$entry][0]
    [IO.Compression.ZipFileExtensions]::ExtractToFile($zip.GetEntry($entry),$file,$false)
    if ((Get-DependencyDigest $file) -ne $files[$entry][1]) {throw "Invalid file $file"}
  }
} finally { $zip.Dispose() }
