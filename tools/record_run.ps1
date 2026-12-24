# Records a test run: the game's own window only (Windows' per-window capture, ffmpeg's gfxcapture:
# no desktop, other windows, notifications or cursor; hardware H.264, a fragmented MP4 that stays
# playable however it stops) and the game's own sound (process loopback: only armoredcore6.exe,
# never the PC's other sound or a microphone). Every run is recorded (the owner, 2026-12-21: "It's better
# to be recording all the time whenever we have these runs"), so GIFs can be cut from any of them.
# Recordings live outside the repo, in D:\RubiconVR-recordings\runN\ (check the folder's size now and
# then; old runs can be moved or deleted).
#
#   tools\record_run.ps1 start [-Note "what this run tests"]   # before starting the game
#   tools\record_run.ps1 stop                                   # after the run
#   tools\record_run.ps1 status
#
# Call it with its output going to a file or the console, never into a pipe (`| tail`): the recorders it
# starts inherit the caller's handles, so a pipe after `start` stays open while they record.
#
# The game's sound comes from process_audio.exe (Genko's tools/process_audio, MIT, same author: Windows
# process loopback). It waits for the game to start and stops when the game exits. Windows hands it the
# sound AFTER the volume mixer: while the game is muted there, the recording is silent (all runs checked,
# 5 to 57, 2026-12-22). `status` and `stop` show its warnings; unmute the game while it runs in Settings >
# System > Sound > Volume mixer (kept per output device). Nothing here changes the mixer.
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

# What process_audio warned about in this run (the game muted in the volume mixer; a silent recording).
function Show-SoundWarnings([string]$Dir) {
    if (-not $Dir -or -not (Test-Path -LiteralPath $Dir)) { return }
    Get-ChildItem -LiteralPath $Dir -Filter '*_audio.err' | ForEach-Object {
        Get-Content -LiteralPath $_.FullName | Where-Object { $_ -match 'WARNING|no longer muted|peak level' } |
            ForEach-Object { Write-Host "sound: $($_ -replace '^process_audio: ', '')" -ForegroundColor Yellow }
    }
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
        # The captured frames are downloaded to ordinary ones (the AMD encoder rejects the capture's
        # D3D11 frames directly: "SubmitInput() failed with error 18", 2026-12-21); h264_amf at
        # 24 Mbit/s; fragmented, so stopping ffmpeg at any moment leaves a playable file.
        # The game's window only (the owner, 2026-12-21: "record an app's specific video and audio so
        # that nothing else comes in"): gfxcapture by the exe's name, without the cursor or border. It
        # needs the window to exist: wait for it (the launcher starts the game; up to 3 minutes).
        $deadline = (Get-Date).AddMinutes(3)
        while (-not (Get-Process armoredcore6 -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowHandle -ne 0 })) {
            if ((Get-Date) -gt $deadline) { Remove-Item -LiteralPath $dir -Recurse -Force; throw 'The game window did not appear within 3 minutes: nothing recorded.' }
            Start-Sleep -Milliseconds 500
        }
        # 144, not 60: with 60 it takes no picture that comes sooner than a 60th of a second after the last one, and of a game at 72 that is
        # every other one: 36 a second (measured 2026-12-24 in runs 92 to 95). Clips are cut to 60 out of this (tools/cut_clip.py).
        $args = @('-hide_banner', '-loglevel', 'warning', '-f', 'lavfi', '-i',
                  'gfxcapture=window_exe=(?i)armoredcore6\.exe:capture_cursor=0:max_framerate=144,hwdownload,format=bgra',
                  '-c:v', 'h264_amf', '-b:v', '24M', '-g', '60', '-movflags', '+frag_keyframe+empty_moov', $video)
        # -g 60: a keyframe (and so a fragment on disk) every second: a stop loses at most the last second.
        # Both recorders' output goes to files, so they never hold the caller's pipe open.
        $ff = Start-Process -FilePath $Ffmpeg -ArgumentList $args -WindowStyle Hidden -RedirectStandardError $log `
            -RedirectStandardOutput (Join-Path $dir "run${n}_ffmpeg.out") -PassThru
        $started = [DateTimeOffset]::Now
        Set-Content -LiteralPath (Join-Path $dir "run${n}_start.txt") -Value ("{0}`n{1:o}`n{2}" -f $started.ToUnixTimeMilliseconds(), $started, $Note) -Encoding utf8
        if (Test-Path -LiteralPath $ProcessAudio) {
            Start-Process -FilePath $ProcessAudio -ArgumentList @('--process', 'armoredcore6.exe', '--out', $audio) -WindowStyle Hidden `
                -RedirectStandardOutput (Join-Path $dir "run${n}_audio.out") -RedirectStandardError (Join-Path $dir "run${n}_audio.err") | Out-Null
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
        Show-SoundWarnings $dir
        Write-Host "Stopped $($procs.Count) recording process(es)."
    }
    'status' {
        $procs = @(Get-RecordingProcesses)
        if ($procs) {
            $dir = (Get-Content -LiteralPath $state -Raw).Trim()
            Write-Host "Recording: $dir"
            Show-SoundWarnings $dir
        } else { Write-Host 'Not recording.' }
        $size = (Get-ChildItem -LiteralPath $Root -Recurse -File -ErrorAction SilentlyContinue | Measure-Object -Sum Length).Sum
        Write-Host ("{0} holds {1:N1} GB" -f $Root, ($size / 1GB))
    }
}
