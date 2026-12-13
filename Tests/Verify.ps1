# Run from the source checkout against an installed Canopy (or your UE 5.9 C++ test host).
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Project,
    [string]$EngineRoot = $env:UE_5_9_ROOT,
    [switch]$SkipBuild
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
    & "$engine/Build/BatchFiles/Build.bat" ($projectName+'Editor') Win64 Development "-Project=$Project" -WaitMutex -DisableUnity *> "$out/Build.log"
    if ($LASTEXITCODE) { throw "Build failed. See $out/Build.log" }
}
foreach ($case in 'Compare','Film') {
    $test = 'GroveInteraction.' + $case
    $log = Join-Path $out "$case.log"
    $opts = @('-game','-unattended','-nop4','-NoSplash','-DisablePlugins=RiderLink','-NoLiveCoding',
        '-d3d12','-RenderOffscreen','-Deterministic','-fps=30','-windowed','-ResX=1280','-ResY=720',
        '-NoVSync','-NoScreenMessages','-GroveAudit',"-GroveProof=$out/$case","-abslog=$log",
        "-ExecCmds=Automation RunTests $test;Quit",'-TestExit=Automation Test Queue Empty')
    & $editor $Project '/Engine/Maps/Entry?game=/Script/Engine.GameModeBase' @opts *> "$out/$case.stdout"
    if ($LASTEXITCODE -or !(Select-String -LiteralPath $log -Pattern ('Result=\{Success\}.*Path=\{' + [regex]::Escape($test) + '\}') -Quiet)) {
        throw "Failed $test. See $log"
    }
    if (Select-String -LiteralPath $log -Pattern 'GroveInteraction/.*missing usage flag|Failed to compile Material.*/GroveInteraction/' -Quiet) {
        throw "Material fallback in $log"
    }
    if ($case -eq 'Compare' -and !(Select-String -LiteralPath $log -SimpleMatch 'GIS_V140_COMPARE' -Quiet)) {
        throw 'Missing mixed-material test'
    }
    if ($case -eq 'Film') {
        $cases = Select-String -LiteralPath $log -Pattern 'GIS_FILM case=(\d+) name=\w+ peak=1 restored=1'
        $numbers = @($cases | ForEach-Object { [int]$_.Matches[0].Groups[1].Value } | Sort-Object -Unique)
        if ($numbers.Count -ne 12 -or $numbers[0] -ne 1 -or $numbers[-1] -ne 12) { throw 'Missing film case' }
        foreach ($frame in 'V01_0054','V05_0040','V10_0129') {
            if (!(Test-Path -LiteralPath "$out/Film/$frame.png")) { throw "Missing $frame" }
        }
    }
    Write-Output "$test passed"
}
