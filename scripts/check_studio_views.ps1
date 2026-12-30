# Run with a built Genesis on a DX12 desktop. Use a fresh output directory.
# This optional visual check is independent of the headless test suite.
param([Parameter(Mandatory=$true)][string]$Out)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$viewer = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..\build\world_viewer')).Path
$exe = (Get-Item -LiteralPath (Join-Path $viewer 'Genesis.exe')).FullName
$folder = [IO.Path]::GetFullPath($Out)
if (Test-Path -LiteralPath $folder) { throw "Choose a new output directory. Already exists: $folder" }
[void](New-Item -ItemType Directory -Path $folder)

function Test-StudioFrame([string]$ImageFile, [int]$Width, [int]$Height) {
    $image = [Drawing.Bitmap]::new($ImageFile)
    try {
        if ($image.Width -ne $Width -or $image.Height -ne $Height) {
            throw "Unexpected size $($image.Width) x $($image.Height) in $ImageFile"
        }
        # Detect a blank or nearly uniform color buffer. Framing and label
        # collisions need human inspection in the generated review sheet.
        $lit = 0
        $dark = 0
        for ($y=7; $y -lt $Height; $y+=13) {
            for ($x=7; $x -lt $Width; $x+=13) {
                $pixel = $image.GetPixel($x,$y)
                $value = $pixel.R + $pixel.G + $pixel.B
                if ($value -gt 390) { $lit++ }
                if ($value -lt 180) { $dark++ }
            }
        }
        if ($lit -lt 20 -or $dark -lt 20) { throw "Check the color buffer in $ImageFile" }
    } finally { $image.Dispose() }
}

function Invoke-StudioFrame([string]$Mode, [int]$Width, [int]$Height, [int]$Sample, [int]$Micros,
                            [string]$Inspect, [switch]$Watch, [string]$Reject) {
    $target = Join-Path $folder $Mode
    $arguments = @('--out', ('"' + $target + '"'), '--studio-shot', $Mode, '--shot-size', $Width, $Height)
    $process = Start-Process -FilePath $exe -WorkingDirectory $viewer -WindowStyle Hidden `
        -ArgumentList $arguments -Wait -PassThru
    $events = @(Get-Content -LiteralPath (Join-Path $target 'events.jsonl') -Encoding utf8 |
        Where-Object { $_ -match '"event":"studio_shot(_failed)?"' } |
        ForEach-Object { ConvertFrom-Json -InputObject $_ })
    if ($events.Count -ne 1) { throw "$Mode produced $($events.Count) capture events" }
    $event = $events[0]
    $file = Join-Path $target 'studio.png'
    if ($Reject) {
        if ($event.event -ne 'studio_shot_failed' -or $event.reason -ne $Reject -or
            (Test-Path -LiteralPath $file) -or (Test-Path -LiteralPath (Join-Path $target 'works'))) {
            throw "Unexpected archive result for $Mode"
        }
        Write-Host "Rejected as expected: $Mode"
        return
    }
    if ($process.ExitCode -ne 0 -or $event.event -ne 'studio_shot' -or $event.sample -ne $Sample -or
        $event.time_us -ne $Micros -or $event.width -ne $Width -or $event.height -ne $Height -or
        ($Watch.IsPresent -ne ($event.preview -eq 'chronograph'))) {
        throw "Unexpected result for $Mode ($($process.ExitCode)): $($event | ConvertTo-Json -Compress)"
    }
    Test-StudioFrame $file $Width $Height
    Write-Host "Captured $Mode  $Width x $Height  frame $Sample  $Micros us"
    "## $Mode"
    ""
    "$Inspect  "
    "$Width x $Height, frame $Sample, $Micros us"
    ""
    "![$Mode]($Mode/studio.png)"
    ""
}

$sheet = @(
    '# Genesis | DX12 visual review'
    ''
    Invoke-StudioFrame engine.room.clean 1440 810 1470 294000 'Check the arm, windows, worktop shadows and full engine in daylight.'
    Invoke-StudioFrame bird.room.moon.clean 1280 720 3000 1200000 'Check the wingtips, arm base and moonlit wall.'
    Invoke-StudioFrame engine.room.wheel.clean 900 650 0 0 '' -Reject 'Conflicting workshop panorama options'
    Invoke-StudioFrame rose 840 610 3246 1623000 'Check the nib, pigment controls, pendant and microphone.'
    Invoke-StudioFrame rose.enamel 1520 960 3246 1623000 'Check both sample pendants beside the current print.'
    Invoke-StudioFrame train.wing 836 608 2250 900000 'Check the wingtip, the right-hand watch and the voice control.'
    Invoke-StudioFrame train.beat.try 1250 773 1500 750000 'Compare the goal hand and the measured crossing.' -Watch
    Invoke-StudioFrame bird.beat.try 1240 762 1875 750000 'Check both wingtips and the watch reading.' -Watch
    Invoke-StudioFrame train.beat.try.archive 900 650 0 0 '' -Reject 'Conflicting chronograph shot options'
    Invoke-StudioFrame rose.settings 1440 900 3246 1623000 'Check both pairs of inversion controls and the mouse look shortcut.'
    Invoke-StudioFrame engine.buddy 960 620 1470 294000 'Check the compact companion header, question field and action buttons.'
    Invoke-StudioFrame train.inline.tools 1580 980 2250 900000 'Compare six equal strokes and their independent displacements.'
    Invoke-StudioFrame train.opposed.buddy 1440 900 2250 900000 'Match the alternating guides to the traces. D has the longest recorded stroke.'
    Invoke-StudioFrame train.star.buddy 1720 1120 2250 900000 'Match the six fixed shafts B through G to the traces. D and G share the longest stroke.'
    Invoke-StudioFrame train.inline.star 900 650 0 0 '' -Reject 'Conflicting multi-slider shot options'
)
$review = Join-Path $folder 'Review.md'
[IO.File]::WriteAllLines($review, [string[]]$sheet, [Text.UTF8Encoding]::new($false))
Write-Host "Inspect the captured frames in $review"
