$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$assets = Join-Path $root 'assets'
[IO.Directory]::CreateDirectory($assets) | Out-Null
$expected = [ordered]@{
    'brc100d.map'='36bac0dc23b3d25bb1b25e4d1c6aab5b4736e83d72f59e796081f98fd30261aa'
    'den520d.map'='06575cc259ea90e6dad003a72f891ab9f82cc9f5e5de4a5f46b90125a46e5f90'
    'ost003d.map'='2081e15b565f6285eb59308b3626a61843763a0df14756ff5906ab0bb8f34c3d'
}
$needed = @()
foreach($file in $expected.Keys) {
    $path = Join-Path $assets $file
    if (Test-Path -LiteralPath $path) {
        if ((Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash -ne $expected[$file]) {
            throw "Unexpected contents in $path. Move it aside before retrying."
        }
    } else { $needed += $file }
}
if ($needed.Count -eq 0) { Write-Host 'All game maps verified.'; exit 0 }
$source = 'https://movingai.com/benchmarks/dao/dao-map.zip'
$archive = Join-Path $assets 'dao-map.zip'
$temp = Join-Path $assets ([Guid]::NewGuid().ToString('N')+'.tmp')
Add-Type -AssemblyName System.IO.Compression.FileSystem
try {
    if (!(Test-Path -LiteralPath $archive)) {
        Write-Host "Downloading the official Moving AI maps from $source"
        [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
        Invoke-WebRequest -UseBasicParsing -Uri $source -OutFile $temp -TimeoutSec 90
        $archive = $temp
    }
    $zip = [IO.Compression.ZipFile]::OpenRead($archive)
    try {
        foreach($file in $needed) {
            $entry = $zip.GetEntry($file)
            if (!$entry -or $entry.Length -gt 1000000) {throw "Invalid entry for $file"}
            $tmpMap = $temp+'.map'
            [IO.Compression.ZipFileExtensions]::ExtractToFile($entry,$tmpMap,$false)
            if ((Get-FileHash -LiteralPath $tmpMap -Algorithm SHA256).Hash -ne $expected[$file]) { throw "Map hash mismatch for $file" }
            [IO.File]::Move($tmpMap, (Join-Path $assets $file))
            Write-Host "Verified $file"
        }
    } finally { $zip.Dispose() }
} finally {
    [IO.File]::Delete($temp)
    [IO.File]::Delete($temp+'.map')
}
