# Run from the source checkout against an installed Canopy (or your UE 5.9 C++ test host).
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Project,
    [string]$EngineRoot = $env:UE_5_9_ROOT,
    [switch]$SkipBuild,
    [switch]$EditorChecks,
    [switch]$Measure,
    [switch]$FrostPairs
)
$ErrorActionPreference = 'Stop'
$Project = (Resolve-Path -LiteralPath $Project).Path
$projectName = [IO.Path]::GetFileNameWithoutExtension($Project)
$hostRoot = Split-Path $Project
$plugin = Join-Path $hostRoot 'Plugins/GroveInteraction'
$descriptor = Join-Path $plugin 'GroveInteraction.uplugin'
if (!(Test-Path -LiteralPath $descriptor)) { throw "Missing $descriptor" }
$engine = Join-Path $EngineRoot 'Engine'
$editor = Join-Path $engine 'Binaries/Win64/UnrealEditor-Cmd.exe'
if (!(Test-Path -LiteralPath $editor)) { throw "Set UE_5_9_ROOT or specify -EngineRoot" }
$out = Join-Path $hostRoot ('Saved/GroveChecks/' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $out | Out-Null
Write-Output $out
$manifest = Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot '../Docs/Assets.json') | ConvertFrom-Json
foreach ($asset in $manifest.PSObject.Properties) {
    $file = Join-Path "$hostRoot/Plugins" $asset.Name
    if ((Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -ne $asset.Value) {
        throw "Different content or Git LFS pointer at $file"
    }
}
if (!$SkipBuild) {
    & "$engine/Build/BatchFiles/Build.bat" ($projectName+'Editor') Win64 Development "-Project=$Project" -WaitMutex -DisableUnity -MaxParallelActions=4 *> "$out/Build.log"
    if ($LASTEXITCODE) { throw "Build failed. See $out/Build.log" }
}
$suite = @('Compare','Thermal','Bindings','Runoff','Shading','Motion','Contacts','Fuel','Branches','Instances','Batches','FrostView','Spatial','Timers','Film')
if ($EditorChecks) { $suite += 'Editor.Stock','Editor.Fracture' }
if ($Measure) { $suite += 'Measure' }
if ($FrostPairs) { $suite += 'PairFrost','PairClock' }
foreach ($case in $suite) {
    $test = 'GroveInteraction.' + $case
    $pair = $case -in 'PairFrost','PairClock'
    if ($pair) { $test = 'GroveInteraction.Measure' }
    $log = Join-Path $out "$case.log"
    $opts = @('-game','-unattended','-nop4','-NoSplash','-DisablePlugins=RiderLink','-NoLiveCoding',
        '-d3d12','-RenderOffscreen','-windowed','-ResX=1280','-ResY=720',
        '-NoVSync','-NoScreenMessages','-GroveAudit',"-GroveProof=$out/$case","-abslog=$log",
        "-ExecCmds=Automation RunTests $test;Quit",'-TestExit=Automation Test Queue Empty')
    if ($pair) { $opts += @("-Grove$case",'-GroveCollectBetween') }
    elseif ($case -notin 'Measure','Spatial','Timers') { $opts += @('-Deterministic','-fps=30') }
    if ($case -like 'Editor.*') { $opts = @($opts | Where-Object { $_ -ne '-game' }) }
    & $editor $Project '/Engine/Maps/Entry?game=/Script/Engine.GameModeBase' @opts *> "$out/$case.stdout"
    if ($LASTEXITCODE -or !(Select-String -LiteralPath $log -SimpleMatch 'TEST COMPLETE. EXIT CODE: 0' -Quiet) -or
        !(Select-String -LiteralPath $log -Pattern ('Result=\{Success\}.*Path=\{' + [regex]::Escape($test) + '\}') -Quiet)) {
        throw "Failed $test. See $log"
    }
    if (Select-String -LiteralPath $log -Pattern 'GroveInteraction[\\/].*(missing usage flag|Failed to compile Material)|Failed to compile Material.*[\\/]GroveInteraction[\\/]' -Quiet) {
        throw "Material fallback in $log"
    }
    if ($case -eq 'Compare' -and !(Select-String -LiteralPath $log -SimpleMatch 'GIS_V140_COMPARE' -Quiet)) {
        throw 'Missing mixed-material test'
    }
    if ($case -eq 'Fuel' -and !(Select-String -LiteralPath $log -Pattern 'GIS_FUEL_ROUTES sites=[1-9]\d* fir=[1-9]\d* plain=0 barrel=0' -Quiet)) {
        throw 'Check authored limbs and socketless fallback'
    }
    if ($case -eq 'FrostView' -and @(Get-ChildItem -LiteralPath "$out/FrostView" -Filter 'Ice_*.png').Count -ne 9) {
        throw 'Incomplete multi-object surface capture'
    }
    if ($pair) {
        $rows = @(Import-Csv -LiteralPath "$out/$case/Pair.csv")
        $detail = @(Import-Csv -LiteralPath "$out/$case/Detail.csv")
        if ($rows.Count -ne 16 -or $detail.Count -ne 16) { throw "Incomplete $case" }
        $order = @(0,1,1,0,1,0,0,1)
        for ($i=0;$i -lt 16;$i++) {
            $bit = $order[$i%8]
            $item = $rows[$i]
            $extra = $detail[$i]
            $batch = $case -eq 'PairClock' -or $bit
            $clock = $batch -and ($case -eq 'PairFrost' -or $bit)
            $mode = if ($case -eq 'PairFrost') { $item.batch } else { $item.clock }
            foreach ($column in 'instance_writes', 'clock_writes') {
                $timed = $extra.("timed_" + $column)
                if ($null -eq $timed -or [long]$timed -lt 0 -or [long]$timed -gt [long]$extra.$column) {
                    throw "Invalid timing window counter $column in $case at row $($i+1)"
                }
            }
            if ([int]$item.round -ne (1+$i%8) -or [int]$mode -ne $bit -or [int]$item.after -ne 0 -or
                [int]$item.scenario -ne (2+[int]($i -ge 8)) -or [double]$item.seconds -lt 30 -or
                [int]$extra.shared_peak -ne (1000*[int]$batch) -or ([int]$extra.clock_writes -gt 0) -ne $clock -or
                ([int]$extra.pages_peak -gt 0) -ne $batch -or ([int64]$extra.surface_writes -eq 0) -ne $batch -or
                ([int64]$extra.instance_writes -gt 0) -ne $batch) {
                throw "Divergent $case at row $($i+1)"
            }
        }
    }
    if ($case -eq 'Spatial') {
        $rows = @(Import-Csv -LiteralPath "$out/Spatial/Spatial.csv")
        if ($rows.Count -ne 18 -or @($rows | Where-Object { $_.matches -ne $_.delivered }).Count) {
            throw 'Incomplete or divergent spatial replay'
        }
    }
    if ($case -eq 'Timers') {
        $rows = @(Import-Csv -LiteralPath "$out/Timers/Timers.csv")
        if ($rows.Count -ne 18 -or @($rows | Where-Object {
            [int]$_.objects -ne 1000 -or [int]$_.ticks -ne 128 -or [double]$_.ms -le 0
        }).Count -or @($rows | Where-Object { $_.mode -eq '1' }).Count -ne 9) {
            throw 'Incomplete timer replay'
        }
    }
    if ($case -eq 'Measure') {
        $rows = @(Import-Csv -LiteralPath "$out/Measure/Performance.csv")
        if ($rows.Count -ne 36 -or @($rows | Where-Object { [int]$_.after -ne 0 -or [double]$_.seconds -lt 30 }).Count) {
            throw 'Incomplete run or lingering carriers'
        }
    }
    if ($case -eq 'Film') {
        $events = Get-Content -Raw -LiteralPath $log
        if (!$events.Contains('GIS_COOK_LOAD assets=141 styles=18 presets=10 materials=38 audio=17 niagara=21') -or
            $events -notmatch 'GIS_STOCK_VIEW case=3 parts=28 ' -or
            $events -notmatch 'GIS_STOCK_VIEW case=4 parts=18 ' -or
            [regex]::Matches($events,'GIS_STOCK_VIEW case=[56] parts=0 fuel=[1-9]').Count -ne 2) {
            throw 'Missing plugin content or stock mesh activation'
        }
        $cases = Select-String -LiteralPath $log -Pattern 'GIS_FILM case=(\d+) name=\w+ peak=1 restored=1'
        $numbers = @($cases | ForEach-Object { [int]$_.Matches[0].Groups[1].Value } | Sort-Object -Unique)
        if ($numbers.Count -ne 12 -or $numbers[0] -ne 1 -or $numbers[-1] -ne 12) { throw 'Missing film case' }
        foreach ($frame in 'V01_0054','V05_0040','V10_0129') {
            if (!(Test-Path -LiteralPath "$out/Film/$frame.png")) { throw "Missing $frame" }
        }
    }
    Write-Output "$test passed ($case)"
}
