# Hidden DX12 windows with deterministic in-app input. Never touch real works.
param(
    [Parameter(Mandatory=$true)][string]$Out,
    [string]$Viewer = (Join-Path $PSScriptRoot '..\build\world_viewer'),
    [switch]$Quick
)
$ErrorActionPreference='Stop'
Add-Type -AssemblyName System.Drawing
$Viewer=(Resolve-Path -LiteralPath $Viewer).Path
$exe=(Get-Item -LiteralPath (Join-Path $Viewer 'Genesis.exe')).FullName
foreach ($stage in 'vs','ps') {
    $shader=Get-Item -LiteralPath (Join-Path $Viewer "shaders/hlsl6/imgui_$stage.cso")
    if (!$shader.Length) {throw "Empty shader $shader"}
}
$folder=[IO.Path]::GetFullPath($Out)
if (Test-Path -LiteralPath $folder) {throw "Expected a new output directory, got $folder"}
[void](New-Item -ItemType Directory -Path $folder)

function Test-MakerCapture {
    param([string]$Mode,[int]$Width,[int]$Height,[string]$Goal,[int]$Parts,[switch]$Fine,[switch]$Block,[switch]$BundledFont)
    $dest=Join-Path $folder $Mode
    $arguments=@('--out',('"'+$dest+'"'),'--studio-shot',$Mode,'--shot-size',$Width,$Height)
    if ($BundledFont) {$arguments+='--test-no-system-cjk-font'}
    $process=Start-Process -FilePath $exe -WorkingDirectory $Viewer -WindowStyle Hidden -ArgumentList $arguments -PassThru
    if (!$process.WaitForExit(120000)) {
        $process.Refresh()
        $title=$process.MainWindowTitle
        if (!$process.HasExited) {$process.Kill();$process.WaitForExit()}
        throw "$Mode timed out ($title)"
    }
    $process.Refresh()
    $result=@(Get-Content -LiteralPath (Join-Path $dest 'events.jsonl') -Encoding utf8 |
        Where-Object {$_ -match '"event":"studio_shot(_failed)?"'} |
        ForEach-Object {ConvertFrom-Json -InputObject $_})
    if ($result.Count -ne 1 -or $result[0].event -ne 'studio_shot') {
        throw "$Mode capture failed $($result | ConvertTo-Json -Compress)"
    }
    $event=$result[0]
    if ($BundledFont) {
        $ready=Get-Content -LiteralPath (Join-Path $dest 'events.jsonl') -Encoding utf8 |
            Where-Object {$_ -match '"event":"ready"'} | ForEach-Object {ConvertFrom-Json -InputObject $_}
        if (!$ready.font_source -or $ready.font_source -eq 'system_cjk') {throw 'Failed to test the bundled CJK font'}
    }
    if ($Block) {
        if ($process.ExitCode -eq 0 -or !$event.diagnostic -or $event.physics -eq 'passed') {throw "$Mode accepted an overlap"}
    } elseif ($process.ExitCode -ne 0 -or $event.diagnostic) {throw "$Mode returned $($event.diagnostic)"}
    if ($Mode -like 'maker*') {
        if ($event.parts -ne $Parts -or $event.goal -ne $Goal -or ($Fine -and !$event.verified)) {
            throw "$Mode state mismatch $($event | ConvertTo-Json -Compress)"
        }
        if ($Mode -in 'maker.tune','maker.walk','maker.assemble','maker.process','maker.run','maker.relay','maker.rack','maker.latch','maker.launch','maker.clamp' -and $event.physics -ne 'passed') {
            throw "$Mode did not finish its physics check"
        }
        if ($Mode -eq 'maker.assemble') {
            $saves=@(Get-ChildItem -LiteralPath (Join-Path $dest 'works\Maker') -File -Filter '*.maker.json')
            $modules=@(Get-ChildItem -LiteralPath (Join-Path $dest 'works\Maker\Modules') -File -Filter '*.module.json')
            if ($event.groups -ne 3 -or $saves.Count -lt 2 -or $modules.Count -ne 1 -or $event.contacts -lt 3) {
                throw "$Mode did not rebuild, save and reopen the assembly"
            }
        }
        if ($Mode -in 'maker.candy','maker.sweet' -and
            ($event.physics -ne 'passed' -or !$event.primary_reached -or !$event.off_checked -or
             $event.off_frames -ne 2401 -or $event.off_mm -lt 54 -or $event.revealed -ne ($Mode -eq 'maker.sweet'))) {
            throw "$Mode lost the independent power-off film or exposed a premature verdict"
        }
        if ($Mode -eq 'maker.remix' -and
            (!$event.sequence_ok -or $event.stroke -ne 4 -or $event.off_frames -ne 5601 -or
             $event.drive_primary -ne 'reached' -or $event.drive_goal -ne 'not_checked' -or
             $event.compared_stroke -ne 3 -or $event.drive_percent -ne 75 -or
             $event.first_over -ne -1 -or $event.ceiling_mm -lt 7 -or $event.ceiling_mm -gt 9.5 -or $event.cards -ne 3)) {
            throw 'Saved rule, counter, limit or independent reduced-power comparison is missing'
        }
        if ($Mode -eq 'maker.shelf') {
            $frames=@(Get-ChildItem -LiteralPath (Join-Path $dest 'works\Maker\Frames') -File -Filter '*.frame.json')
            if ($event.cards -ne 2 -or $frames.Count -ne 2) {throw 'Missing named versions or historical frames'}
        }
        if ($Mode -eq 'maker.spin' -and ($event.rpm -lt 370 -or !$event.revealed -or $event.physics -ne 'passed')) {
            throw 'Free centred rotor did not expose a measured speed'
        }
        if ($Mode -eq 'maker.window' -and (!$event.off_checked -or $event.stroke -ne 4 -or !$event.sequence_ok -or
            $event.first_over -ne -1 -or $event.ceiling_mm -lt 9.1 -or $event.primary_reached)) {
            throw 'Timed handoff example should miss only the holding time'
        }
        if ($Mode -eq 'maker.layout' -and (!$event.off_checked -or $event.stroke -ne 4 -or !$event.sequence_ok -or
            $event.first_over -ne -1 -or $event.ceiling_mm -gt 8 -or !$event.primary_reached)) {
            throw 'Alternative layout did not solve the same problem'
        }
        if ($Mode -eq 'maker.audit' -and (!$event.verification_complete -or !$event.changed -or $event.verified -or
            $event.ceiling_mm -le 9.39 -or $event.fine_ceiling_mm -le 9.38 -or $event.fine_ceiling_mm -gt 9.39)) {
            throw 'A disagreement across time steps must withhold the combined verdict'
        }
        if ($Mode -eq 'maker.unchecked' -and
            ($event.off_checked -or $event.off_frames -ne 0 -or !$event.off_diagnostic -or !$event.revealed)) {
            throw 'Zero original power must immediately report an unchecked control'
        }
        if ($Mode -eq 'maker.branch' -and
            ($event.physics -ne 'passed' -or $event.cards -ne 1 -or !$event.revealed -or $event.off_checked)) {
            throw 'Did not preserve the original while remaking the free toy'
        }
        if ($Mode -eq 'maker.process' -and ($event.changed -or $event.contacts -ne 3)) {
            throw "$Mode lost the second integration or reported different end teeth"
        }
        if ($Mode -eq 'maker.drive' -and ($event.drive_percent -ne 0 -or $event.drive_goal -ne 'missed' -or $event.physics -ne 'passed')) {
            throw "$Mode did not isolate drive power"
        }
        if ($Mode -in 'maker.signal','maker.timer' -and
            (!$event.off_checked -or !$event.primary_reached -or $event.physics -ne 'passed' -or
            ($Mode -eq 'maker.signal' -and $event.off_mm -gt .001) -or
            ($Mode -eq 'maker.timer' -and $event.off_mm -lt 50))) {throw "$Mode missed the second condition"}
        if ($Mode -eq 'maker.blocked' -and ($event.loaded_stops -ne 1 -or $event.physics -ne 'passed')) {
            throw "$Mode did not identify a loaded stop"
        }
        if ($Mode -eq 'maker.hanger' -and $event.preview_parts -ne 1) {throw 'No component preview'}
        if ($Mode -in 'maker.suspension','maker.friction' -and $event.physics -ne 'passed') {throw "$Mode incomplete"}
    }
    $image=[Drawing.Bitmap]::new((Join-Path $dest 'studio.png'))
    try {
        if ($image.Width -ne $Width -or $image.Height -ne $Height) {throw "$Mode changed image size"}
        $light=0
        $dark=0
        for ($y=6;$y -lt $Height;$y+=11) {
            for ($x=5;$x -lt $Width;$x+=11) {
                $pixel=$image.GetPixel($x,$y)
                $v=$pixel.R+$pixel.G+$pixel.B
                if ($v -gt 385) {$light++}
                if ($v -lt 175) {$dark++}
            }
        }
        if ($light -lt 18 -or $dark -lt 30) {throw "$Mode empty framebuffer"}
    } finally {$image.Dispose()}
    Write-Output "$Mode $Width x $Height   $($event.physics)   $($event.goal)"
}

Test-MakerCapture 'maker' 1400 875 'not_checked' 6
Test-MakerCapture 'maker.candy' 1280 800 'missed' 6
Test-MakerCapture 'maker.remix' 1540 970 'reached' 7
Test-MakerCapture 'maker.tune' 1360 850 'reached' 3 -Fine
Test-MakerCapture 'maker.walk' 1280 800 'missed' 2
Test-MakerCapture 'maker.assemble' 1360 850 'not_checked' 5
Test-MakerCapture 'maker.process' 1480 925 'reached' 5 -Fine
Test-MakerCapture 'maker.drive' 1440 900 'reached' 5
Test-MakerCapture 'maker.signal' 1440 900 'reached' 5
Test-MakerCapture 'maker.timer' 1440 900 'missed' 5
Test-MakerCapture 'maker.relay' 1440 900 'reached' 5
Test-MakerCapture 'maker.overlap' 1120 700 'not_checked' 3 -Block
if (!$Quick) {
    Test-MakerCapture 'maker.sweet' 960 620 'missed' 6
    Test-MakerCapture 'maker.shelf' 1360 850 'not_checked' 6
    Test-MakerCapture 'maker.branch' 1280 800 'not_checked' 5
    Test-MakerCapture 'maker.spin' 1120 700 'not_checked' 1
    Test-MakerCapture 'maker.unchecked' 1200 750 'not_checked' 6
    Test-MakerCapture 'maker.rules' 1120 700 'reached' 7
    Test-MakerCapture 'maker.count' 1360 850 'reached' 7
    Test-MakerCapture 'maker.window' 1440 900 'missed' 7
    Test-MakerCapture 'maker.layout' 1440 900 'reached' 7
    Test-MakerCapture 'maker.audit' 1500 960 'not_checked' 7
    Test-MakerCapture 'maker.problems' 1180 737 'not_checked' 3 -BundledFont
    Test-MakerCapture 'maker.friction' 1366 768 'missed' 2
    Test-MakerCapture 'maker.suspension' 1366 768 'missed' 1
    Test-MakerCapture 'maker.hanger' 1200 750 'not_checked' 0
    Test-MakerCapture 'maker.run' 960 620 'missed' 3
    Test-MakerCapture 'maker.rack' 1360 850 'reached' 2
    Test-MakerCapture 'maker.latch' 1100 700 'reached' 2
    Test-MakerCapture 'maker.launch' 1280 800 'reached' 2
    Test-MakerCapture 'maker.clamp' 1360 850 'reached' 3
    Test-MakerCapture 'maker.blocked' 1280 800 'missed' 3
    Test-MakerCapture 'maker.bill' 1280 800 'not_checked' 3
    Test-MakerCapture 'maker.library' 1200 750 'not_checked' 5
    Test-MakerCapture 'maker.pack' 1152 720 'not_checked' 5
    Test-MakerCapture 'maker.blank' 1000 640 'not_checked' 0
    Test-MakerCapture 'rose' 1280 800 'not_checked' 0
}
