# Background test run of the game with Better MTX (test.cpp): the window stays off the screen (one pixel column at
# the right edge, under every other window) and never takes the focus, no controller / speaker / haptics / Discord,
# sound muted, Start tapped on a virtual controller to get past the intro videos, closed after -Quit seconds.
# The log goes to BetterMTX-test.log in the game folder (the player's BetterMTX.log is left alone).
#   pwsh plugin\test\bgtest.ps1 [-Game C:\Games\MTX\Game] [-Quit 60] [-Start 25] [-Out copy.log] [-Extra trace=30]
# Frame statistics from the background are for comparing builds: the game shares the CPU and GPU with whatever is
# in front, so it doesn't reach the smoothness it has as the active window.
param([string]$Game = 'C:\Games\MTX\Game', [int]$Quit = 60, [int]$Start = 25, [string]$Out = '', [string]$Extra = '')

Add-Type -Namespace BgTest -Name U -MemberDefinition @'
[DllImport("user32.dll")] public static extern System.IntPtr GetForegroundWindow();
[DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(System.IntPtr h, out uint pid);
'@
if (Get-Process MTX -ErrorAction SilentlyContinue | Where-Object { $_.Threads.Count -gt 0 }) { 'The game is running: no test.'; return }
$env:BMTX_TEST = "quit=$Quit,start=$Start" + $(if ($Extra) { ",$Extra" })
$p = Start-Process (Join-Path $Game 'MTX.exe') -WorkingDirectory $Game -PassThru
Remove-Item Env:BMTX_TEST
$focus = 0
for ($i = 0; $i -lt $Quit + 25 -and !$p.HasExited; $i++) {
    $owner = 0
    [void][BgTest.U]::GetWindowThreadProcessId([BgTest.U]::GetForegroundWindow(), [ref]$owner)
    if ($owner -eq $p.Id) { $focus++ }
    Start-Sleep 1
}
if (!$p.HasExited) { "Still running after $($Quit + 25) s: ending it."; Stop-Process -Id $p.Id -Force }
"The game had the focus for $focus s."
$log = Join-Path $Game 'BetterMTX-test.log'
if ($Out) { Copy-Item $log $Out -Force; $log = $Out }
Select-String $log -Pattern 'frames \(|slow frame|front end|ERROR' | ForEach-Object { $_.Line }
