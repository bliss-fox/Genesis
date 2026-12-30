# PowerShell 7. Package only runtime manifest entries and known source assets.
param([Parameter(Mandatory=$true)][string]$Out)
$ErrorActionPreference='Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem
$repo=(Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
$viewer=(Resolve-Path -LiteralPath (Join-Path $repo 'build/world_viewer')).Path
$manifest=Join-Path $repo 'build/viewer-deps/cmake/runtime_files.inc'
$output=[IO.Path]::GetFullPath($Out)
if ([IO.Path]::GetExtension($output) -ne '.zip') {throw 'Supply a new .zip file'}
$files=[Collections.Generic.SortedDictionary[string,string]]::new([StringComparer]::OrdinalIgnoreCase)

function Add-MakerRuntimeFile([string]$Key,[string]$File,[long]$Expected=0) {
    if ($Key -notmatch '^[a-zA-Z0-9_. /-]+$' -or $Key -match '\.\.|^/|(^|/)(works|sessions|settings)(/|$)') {
        throw "Unexpected package entry $Key"
    }
    $entry=Get-Item -LiteralPath $File
    if ($entry.Length -lt 1 -or ($Expected -gt 0 -and $entry.Length -ne $Expected) -or
        ($entry.Attributes -band [IO.FileAttributes]::ReparsePoint)) {throw "Invalid asset $File"}
    $files.Add($Key,$entry.FullName)
}

Add-MakerRuntimeFile 'Genesis.exe' (Join-Path $viewer 'Genesis.exe')
Add-MakerRuntimeFile 'start.json' (Join-Path $repo 'apps/world_viewer/cases/start.json')
Add-MakerRuntimeFile 'README.txt' (Join-Path $repo 'docs/MAKER.md')
foreach ($practice in 'suspension.maker.json','friction.maker.json','hanger.module.json','candy-window.maker.json') {
    $source=Join-Path $repo "apps/world_viewer/cases/maker/$practice"
    if ((Get-FileHash -LiteralPath $source).Hash -ne (Get-FileHash -LiteralPath (Join-Path $viewer "practice/$practice")).Hash) {
        throw "Rebuild the viewer before packaging $practice"
    }
    Add-MakerRuntimeFile "practice/$practice" $source
}
foreach ($row in Get-Content -LiteralPath $manifest) {
    if ($row -notmatch '^\{"([\w.-]+\.dll|shaders/hlsl6/[\w./-]+\.cso|fonts/[\w.-]+\.otf)", (\d+)\},$') {
        throw "Unexpected runtime declaration $row"
    }
    $key=$Matches[1]
    $bytes=[long]$Matches[2]
    Add-MakerRuntimeFile $key (Join-Path $viewer $key) $bytes
}
foreach ($license in 'Chrono','Eigen','ImGui','ImPlot','nlohmann','NotoSansCJK-OFL','OCCT','third_party_software','WickedEngine') {
    Add-MakerRuntimeFile "licenses/$license.txt" (Join-Path $viewer "licenses/$license.txt")
}
foreach ($area in 'examples','materials') {
    $dir=Join-Path $viewer $area
    foreach ($item in Get-ChildItem -LiteralPath $dir -File -Recurse) {
        $rel=[IO.Path]::GetRelativePath($dir,$item.FullName).Replace('\','/')
        $src=if ($area -eq 'materials') {"apps/world_viewer/materials/$rel"}
            elseif ($rel -eq 'train-twin-fan.json') {"apps/world_viewer/cases/$rel"}
            else {"native/world/examples/$rel"}
        $source=Join-Path $repo $src
        if (!(Test-Path -LiteralPath $source -PathType Leaf)) {continue}
        if ((Get-FileHash -LiteralPath $source).Hash -ne (Get-FileHash -LiteralPath $item.FullName).Hash) {
            throw "Inconsistent example or material $rel"
        }
        Add-MakerRuntimeFile "$area/$rel" $source
    }
}
if (($files.Keys | Where-Object {$_ -like '*.cso'}).Count -ne 402 -or !$files.ContainsKey('world.dll') -or
    !$files.ContainsKey('shaders/hlsl6/imgui_ps.cso') -or !$files.ContainsKey('shaders/hlsl6/imgui_vs.cso') -or
    !$files.ContainsKey('examples/engine-single.json') -or !$files.ContainsKey('materials/CREDITS.md')) {
    throw 'Incomplete build'
}
$stream=[IO.File]::Open($output,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::None)
try {
    $archive=[IO.Compression.ZipArchive]::new($stream,[IO.Compression.ZipArchiveMode]::Create,$true)
    try {
        foreach ($entry in $files.GetEnumerator()) {
            [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive,$entry.Value,
                ('Genesis-Maker/'+$entry.Key),[IO.Compression.CompressionLevel]::Optimal)
        }
    } finally {$archive.Dispose()}
} finally {$stream.Dispose()}
$verify=[IO.Compression.ZipFile]::OpenRead($output)
try {
    if ($verify.Entries.Count -ne $files.Count) {throw 'Zip entry count does not match the manifest'}
    foreach ($item in $verify.Entries) {
        $relative=$item.FullName.Substring('Genesis-Maker/'.Length)
        if (!$files.ContainsKey($relative) -or $item.Length -ne (Get-Item -LiteralPath $files[$relative]).Length) {
            throw "Package verification failed for $relative"
        }
    }
} finally {$verify.Dispose()}
Write-Output "$($files.Count) files packaged"
Get-FileHash -LiteralPath $output -Algorithm SHA256
