# Records a test run: the screen (ffmpeg's desktop duplication, hardware H.264, a fragmented MP4 that
# stays playable however it stops) and the game's own sound (process loopback: only armoredcore6.exe,
# never the PC's other sound or a microphone). Every run is recorded (the owner, 2026-12-21: "It's better
# to be recording all the time whenever we have these runs"), so GIFs can be cut from any of them.
# Recordings live outside the repo, in D:\RubiconVR-recordings\runN\ (check the folder's size now and
# then; old runs can be moved or deleted).
#
#   tools\record_run.ps1 start [-Note "what this run tests"]   # before starting the game
#   tools\record_run.ps1 stop                                   # after the run
#   tools\record_run.ps1 status
#
# The game's sound comes from process_audio.exe (Genko's tools/process_audio, MIT, same author: Windows
# process loopback). It waits for the game to start and stops when the game exits.
param(
    [Parameter(Mandatory = $true, Position = 0)][ValidateSet('start', 'stop', 'status')][string]$Action,
    [string]$Note = '',
    [string]$Root = 'D:\RubiconVR-recordings',
    [string]$Ffmpeg = $(if ($env:FFMPEG) { $env:FFMPEG } else { "$env:LOCALAPPDATA\hermes\tools\ffmpeg-9.0.1-win32-x64\bin\ffmpeg.exe" }),
    [string]$ProcessAudio = 'C:\Apps\tsushimavr\build\housekeeping\build\beta\build\bin\process_audio.exe'
)
$ErrorActionPreference = 'Stop'
$state = Join-Path $Root 'current.txt'

function Get-RecordingProcesses {
    # Only our own: ffmpeg whose command line writes into $Root, and process_audio writing there.
    Get-CimInstance Win32_Process -Filter "Name='ffmpeg.exe' OR Name='process_audio.exe'" |
        Where-Object { $_.CommandLine -and $_.CommandLine.Contains($Root) }
}

switch ($Action) {
    'start' {
        if (Get-RecordingProcesses) { throw "A recording is already running: tools\record_run.ps1 stop first." }
        if (-not (Test-Path -LiteralPath $Ffmpeg)) { throw "ffmpeg not found: $Ffmpeg (set FFMPEG)" }
        New-Item -ItemType Directory -Force -Path $Root | Out-Null
        $n = 1 + (@(Get-ChildItem -LiteralPath $Root -Directory -Filter 'run*' |
            ForEach-Object { [int]($_.Name -replace '\D', '') }) + 0 | Measure-Object -Maximum).Maximum
        $dir = Join-Path $Root "run$n"
        New-Item -ItemType Directory -Path $dir | Out-Null
        $video = Join-Path $dir "run$n.mp4"
        $audio = Join-Path $dir "run${n}_game.wav"
        $log = Join-Path $dir "run${n}_ffmpeg.log"
        # ddagrab: desktop duplication of the main screen at 60 fps, downloaded to ordinary frames (the
        # AMD encoder rejects ddagrab's D3D11 frames directly: "SubmitInput() failed with error 18",
        # 2026-12-21); h264_amf at 12 Mbit/s; fragmented, so stopping ffmpeg at any moment leaves a
        # playable file.
        $args = @('-hide_banner', '-loglevel', 'warning', '-f', 'lavfi', '-i', 'ddagrab=0:framerate=60,hwdownload,format=bgra',
                  '-c:v', 'h264_amf', '-b:v', '12M', '-g', '60', '-movflags', '+frag_keyframe+empty_moov', $video)
        # -g 60: a keyframe (and so a fragment on disk) every second: a stop loses at most the last second.
        $ff = Start-Process -FilePath $Ffmpeg -ArgumentList $args -WindowStyle Hidden -RedirectStandardError $log -PassThru
        $started = [DateTimeOffset]::Now
        Set-Content -LiteralPath (Join-Path $dir "run${n}_start.txt") -Value ("{0}`n{1:o}`n{2}" -f $started.ToUnixTimeMilliseconds(), $started, $Note) -Encoding utf8
        if (Test-Path -LiteralPath $ProcessAudio) {
            Start-Process -FilePath $ProcessAudio -ArgumentList @('--process', 'armoredcore6.exe', '--out', $audio) -WindowStyle Hidden | Out-Null
        } else {
            Write-Host "process_audio.exe not found ($ProcessAudio): video only." -ForegroundColor Yellow
        }
        Set-Content -LiteralPath $state -Value $dir -Encoding utf8
        Write-Host "Recording run$n (ffmpeg pid $($ff.Id)) into $dir"
    }
    'stop' {
        $procs = @(Get-RecordingProcesses)
        # The video: stopped now (fragmented MP4, playable as it is). The sound: process_audio ends by
        # itself when the game exits and then writes its WAV header; it's stopped only if it's still
        # running 5 s later (the game still open).
        foreach ($p in $procs | Where-Object Name -eq 'ffmpeg.exe') { Stop-Process -Id $p.ProcessId -Force -ErrorAction SilentlyContinue }
        foreach ($p in $procs | Where-Object Name -eq 'process_audio.exe') {
            try { Wait-Process -Id $p.ProcessId -Timeout 5 -ErrorAction Stop } catch { Stop-Process -Id $p.ProcessId -Force -ErrorAction SilentlyContinue }
        }
        $dir = if (Test-Path -LiteralPath $state) { (Get-Content -LiteralPath $state -Raw).Trim() } else { '' }
        Remove-Item -LiteralPath $state -ErrorAction SilentlyContinue
        if ($dir -and (Test-Path -LiteralPath $dir)) {
            Get-ChildItem -LiteralPath $dir | ForEach-Object { "{0,10:N0}  {1}" -f $_.Length, $_.Name }
        }
        Write-Host "Stopped $($procs.Count) recording process(es)."
    }
    'status' {
        $procs = @(Get-RecordingProcesses)
        if ($procs) { Write-Host "Recording: $((Get-Content -LiteralPath $state -Raw).Trim())" } else { Write-Host 'Not recording.' }
        $size = (Get-ChildItem -LiteralPath $Root -Recurse -File -ErrorAction SilentlyContinue | Measure-Object -Sum Length).Sum
        Write-Host ("{0} holds {1:N1} GB" -f $Root, ($size / 1GB))
    }
}
