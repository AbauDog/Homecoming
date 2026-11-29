# 批次對戰模擬器（不需要顯示卡）：無畫面跑 N 場 A 艦隊 vs B 艦隊，輸出 CSV 與摘要。
# 用法：
#   .\RunBattleSim.ps1 -A "Destroyer:2" -B "Escort:4" -Runs 100
#   .\RunBattleSim.ps1 -A "Cruiser:1" -B "Destroyer:1,Escort:2" -Runs 50 -Distance 4000 -NoBuild
# 艦隊格式：程式ID:數量，多種用逗號分隔（程式ID 見 Data/Spec/Ships.json）。
# CSV 預設存到 Homecoming\Saved\BattleSim\（含 BOM 的 UTF-8，可直接用 Excel 開啟）。
param(
	[Parameter(Mandatory = $true)][string]$A,
	[Parameter(Mandatory = $true)][string]$B,
	[int]$Runs = 50,
	[int]$Seed = 1,
	[int]$Distance = 2500,
	[int]$Spacing = 80,
	[int]$Jitter = 20,
	[int]$MaxSec = 600,
	[ValidateSet('Min', 'Max')][string]$Standoff = 'Min',  # 暫定 AI 停在最短（全武器開火）或最遠（放風箏）攻擊射程的 80%
	[string]$Out = '',
	[switch]$NoBuild,
	[string]$EngineDir = ''
)
$ErrorActionPreference = 'Stop'
$proj = Join-Path $PSScriptRoot 'Homecoming.uproject'

if (-not $EngineDir) {
	$EngineDir = @("$env:USERPROFILE\Epic Games\UE_5.8", "$env:ProgramFiles\Epic Games\UE_5.8") | Where-Object { Test-Path $_ } | Select-Object -First 1
	if (-not $EngineDir) { throw '找不到 UE 5.8，請用 -EngineDir 指定引擎資料夾' }
}

if (-not $NoBuild) {
	Write-Host "== 編譯 HomecomingEditor ==" -ForegroundColor Cyan
	& "$EngineDir\Engine\Build\BatchFiles\Build.bat" HomecomingEditor Win64 Development "-Project=$proj" -WaitMutex
	if ($LASTEXITCODE -ne 0) { throw "編譯失敗（結束代碼 $LASTEXITCODE）" }
}

Write-Host "== 批次對戰：A = $A，B = $B，$Runs 場 ==" -ForegroundColor Cyan
$log = Join-Path $PSScriptRoot 'Saved\Logs\BattleSim.log'
New-Item -ItemType Directory -Force (Split-Path $log) | Out-Null
$cmdArgs = @($proj, '-run=HomecomingBattleSim', "-A=$A", "-B=$B", "-Runs=$Runs", "-Seed=$Seed", "-Distance=$Distance",
	"-Spacing=$Spacing", "-Jitter=$Jitter", "-MaxSec=$MaxSec", "-Standoff=$Standoff", '-nullrhi', '-unattended', '-nopause', '-nosplash', '-NoSound', '-stdout', '-FullStdOutLogOutput')
if ($Out) { $cmdArgs += "-Out=$Out" }
& "$EngineDir\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" @cmdArgs *> $log
$code = $LASTEXITCODE

$lines = Get-Content $log   # PowerShell 5.1 的 *> 會寫成 UTF-16（含 BOM），不指定編碼讓它自動判斷
$lines | Select-String 'LogBattleSim: (Display|Error|Warning)' | ForEach-Object {
	$text = $_.Line -replace '^.*LogBattleSim: (Display|Error|Warning): ', ''
	if ($_.Line -match 'Error') { Write-Host $text -ForegroundColor Red } else { Write-Host $text }
}
if ($code -ne 0) { Write-Host "結束代碼 $code，完整記錄：$log" -ForegroundColor Red }
exit $code
