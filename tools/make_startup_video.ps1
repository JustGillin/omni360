# Converts a video into the kind Omni360's startup video plays: WMV9 Main
# (WMV3) with WMA sound, 1280x720. The Xbox 360's video player refused
# VC-1 Advanced, WMV8 and files with no sound track when tested on a console
# (December 2026), so this asks for exactly that. It uses Windows' own
# encoders (Windows 10 or 11), so nothing has to be installed.
#
#   powershell -ExecutionPolicy Bypass -File tools\make_startup_video.ps1 -In clip.mp4 [-Out startup.wmv] [-Mbps 4]
#
# The source needs a sound track - a silent one is fine. Put the result in
# Omni360's Videos folder, or pick it from a USB stick in Settings ->
# Personalize -> Startup animation -> Video.
param(
    [Parameter(Mandatory = $true)][string]$In,
    [string]$Out = "",
    [double]$Mbps = 4
)
$ErrorActionPreference = "Stop"

$In = (Resolve-Path $In).Path
if ($Out -eq "") { $Out = [IO.Path]::ChangeExtension($In, ".wmv") }
$Out = [IO.Path]::GetFullPath($Out)
if ($Out -eq $In) { Write-Error "The output would replace the input; give -Out a different name." }

Add-Type -AssemblyName System.Runtime.WindowsRuntime
$null = [Windows.Storage.StorageFile, Windows.Storage, ContentType = WindowsRuntime]
$null = [Windows.Media.Transcoding.MediaTranscoder, Windows.Media.Transcoding, ContentType = WindowsRuntime]
$null = [Windows.Media.MediaProperties.MediaEncodingProfile, Windows.Media.MediaProperties, ContentType = WindowsRuntime]

# WinRT's async calls, waited on from PowerShell.
$extensions = [System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object { $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 }
$asTask = $extensions | Where-Object { $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1' } | Select-Object -First 1
$asTaskProgress = $extensions | Where-Object { $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncActionWithProgress`1' } | Select-Object -First 1
function Wait-Result($operation, [Type]$type) {
    $task = $asTask.MakeGenericMethod($type).Invoke($null, @($operation))
    $task.Wait(-1) | Out-Null
    $task.Result
}

$source = Wait-Result ([Windows.Storage.StorageFile]::GetFileFromPathAsync($In)) ([Windows.Storage.StorageFile])
$sourceProfile = Wait-Result ([Windows.Media.MediaProperties.MediaEncodingProfile]::CreateFromFileAsync($source)) ([Windows.Media.MediaProperties.MediaEncodingProfile])
if ($null -eq $sourceProfile.Audio) {
    Write-Error "The video has no sound track, and the Xbox 360's player won't play one without. Add a silent track in a video editor first."
}

$folder = Wait-Result ([Windows.Storage.StorageFolder]::GetFolderFromPathAsync([IO.Path]::GetDirectoryName($Out))) ([Windows.Storage.StorageFolder])
$target = Wait-Result ($folder.CreateFileAsync([IO.Path]::GetFileName($Out), [Windows.Storage.CreationCollisionOption]::ReplaceExisting)) ([Windows.Storage.StorageFile])

$profile = [Windows.Media.MediaProperties.MediaEncodingProfile]::CreateWmv([Windows.Media.MediaProperties.VideoEncodingQuality]::HD720p)
$profile.Video.Subtype = "WMV3"
# The source's shape kept, as large as fits in 1280x720 (even sizes); Omni360
# puts black round a video that isn't 16:9 rather than stretching it.
$sw = [double]$sourceProfile.Video.Width; $sh = [double]$sourceProfile.Video.Height
if ($sw -gt 0 -and $sh -gt 0) {
    $scale = [Math]::Min(1280 / $sw, 720 / $sh)
    $profile.Video.Width = [uint32]([Math]::Floor($sw * $scale / 2) * 2)
    $profile.Video.Height = [uint32]([Math]::Floor($sh * $scale / 2) * 2)
    $profile.Video.PixelAspectRatio.Numerator = 1
    $profile.Video.PixelAspectRatio.Denominator = 1
}
$profile.Video.Bitrate = [uint32]($Mbps * 1000000)
$profile.Audio.Subtype = "WMA8"

$transcoder = New-Object Windows.Media.Transcoding.MediaTranscoder
$prepared = Wait-Result ($transcoder.PrepareFileTranscodeAsync($source, $target, $profile)) ([Windows.Media.Transcoding.PrepareTranscodeResult])
if (-not $prepared.CanTranscode) {
    Write-Error "Windows can't convert this video ($($prepared.FailureReason))."
}
Write-Host "Converting..."
$task = $asTaskProgress.MakeGenericMethod([double]).Invoke($null, @($prepared.TranscodeAsync()))
$task.Wait(-1) | Out-Null
$size = (Get-Item $Out).Length / 1MB
Write-Host ("Made {0} ({1:N1} MB)" -f $Out, $size)
