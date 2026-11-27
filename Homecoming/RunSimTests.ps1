# 編譯並執行模擬核心測試（不需要顯示卡）。
# 用法：在 PowerShell 執行  .\RunSimTests.ps1
#       只跑測試不重新編譯：.\RunSimTests.ps1 -NoBuild
param(
	[switch]$NoBuild,
	[string]$Filter = 'Homecoming.Sim',
	[string]$EngineDir = ''
)
$ErrorActionPreference = 'Stop'
$proj = Join-Path $PSScriptRoot 'Homecoming.uproject'

if (-not $EngineDir) {
	# 依序找：使用者資料夾（新版 Launcher）→ Program Files（舊版 Launcher）
	$EngineDir = @("$env:USERPROFILE\Epic Games\UE_5.8", "$env:ProgramFiles\Epic Games\UE_5.8") | Where-Object { Test-Path $_ } | Select-Object -First 1
	if (-not $EngineDir) { throw '找不到 UE 5.8，請用 -EngineDir 指定引擎資料夾' }
}

if (-not $NoBuild) {
	Write-Host "== 編譯 HomecomingEditor ==" -ForegroundColor Cyan
	& "$EngineDir\Engine\Build\BatchFiles\Build.bat" HomecomingEditor Win64 Development "-Project=$proj" -WaitMutex
	if ($LASTEXITCODE -ne 0) { throw "編譯失敗（結束代碼 $LASTEXITCODE）" }
}

Write-Host "== 執行測試：$Filter ==" -ForegroundColor Cyan
$log = Join-Path $PSScriptRoot 'Saved\Logs\SimTests.log'
New-Item -ItemType Directory -Force (Split-Path $log) | Out-Null
& "$EngineDir\Engine\Binaries\Win64\UnrealEditor-Cmd.exe" $proj "-ExecCmds=Automation RunTests $Filter" '-TestExit=Automation Test Queue Empty' `
	"-ReportExportPath=$PSScriptRoot\Saved\TestReport" -nullrhi -unattended -nopause -nosplash -NoSound -stdout -FullStdOutLogOutput *> $log

$lines = Get-Content $log   # PowerShell 5.1 的 *> 會寫成 UTF-16（含 BOM），不指定編碼讓它自動判斷
$results = $lines | Select-String 'Test Completed\. Result=\{(\w+)\} Name=\{([^}]+)\}'
$failed = 0
foreach ($m in $results) {
	$ok = $m.Matches[0].Groups[1].Value -eq 'Success'
	if (-not $ok) { $failed++ }
	Write-Host ("  {0} {1}" -f ($(if ($ok) { '✔' } else { '✘' })), $m.Matches[0].Groups[2].Value) -ForegroundColor ($(if ($ok) { 'Green' } else { 'Red' }))
}
$lines | Select-String 'LogAutomationController: Error|校驗碼|到達 tick' | ForEach-Object { Write-Host ('    ' + $_.Line.Split(']')[-1].Trim()) }
if (-not $results) { throw "沒有測試結果，請查看 $log" }
Write-Host ("共 {0} 項，失敗 {1} 項。完整記錄：{2}" -f $results.Count, $failed, $log)
exit $failed
