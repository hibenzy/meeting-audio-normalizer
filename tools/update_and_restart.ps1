param(
    [Parameter(Mandatory = $true)][uint32]$TargetProcessId,
    [Parameter(Mandatory = $true)][string]$ArchivePath,
    [Parameter(Mandatory = $true)][string]$InstallDirectory,
    [Parameter(Mandatory = $true)][string]$ExecutableName
)

$ErrorActionPreference = 'Stop'
$installRoot = [System.IO.Path]::GetFullPath($InstallDirectory).TrimEnd('\')
$archive = [System.IO.Path]::GetFullPath($ArchivePath)
$stageRoot = "$archive.stage"
$backupRoot = "$archive.backup"
$backups = [System.Collections.Generic.List[object]]::new()
$installedExecutable = Join-Path $installRoot $ExecutableName

function Show-UpdateError([string]$message) {
    try {
        Add-Type -AssemblyName System.Windows.Forms
        [System.Windows.Forms.MessageBox]::Show(
            $message,
            'Meeting Audio Normalizer 更新失败',
            [System.Windows.Forms.MessageBoxButtons]::OK,
            [System.Windows.Forms.MessageBoxIcon]::Error) | Out-Null
    } catch {
        [Console]::Error.WriteLine($message)
    }
}

try {
    while (Get-Process -Id $TargetProcessId -ErrorAction SilentlyContinue) {
        Start-Sleep -Milliseconds 250
    }
    if (Test-Path -LiteralPath $stageRoot) {
        throw '更新暂存目录已存在。为避免覆盖其内容，安装已停止。'
    }
    if (Test-Path -LiteralPath $backupRoot) {
        throw '更新备份目录已存在。为避免覆盖其内容，安装已停止。'
    }
    [System.IO.Directory]::CreateDirectory($stageRoot) | Out-Null
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [System.IO.Compression.ZipFile]::ExtractToDirectory($archive, $stageRoot)
    $packageRoots = @(Get-ChildItem -LiteralPath $stageRoot -Directory)
    if ($packageRoots.Count -ne 1) {
        throw '更新包目录结构无效。'
    }
    $payloadRoot = $packageRoots[0].FullName
    if (-not (Test-Path -LiteralPath (Join-Path $payloadRoot $ExecutableName) -PathType Leaf)) {
        throw "更新包中找不到 $ExecutableName。"
    }

    $rootPrefix = $installRoot + [System.IO.Path]::DirectorySeparatorChar
    $files = @(Get-ChildItem -LiteralPath $payloadRoot -File -Recurse |
        Sort-Object @{ Expression = { if ($_.Name -ieq $ExecutableName) { 1 } else { 0 } } })
    foreach ($source in $files) {
        $relativePath = $source.FullName.Substring($payloadRoot.Length).TrimStart('\', '/')
        if ($relativePath -ieq 'MeetingAudioNormalizer.settings') {
            continue
        }
        if ($relativePath -ieq '使用说明.txt' -and
            (Test-Path -LiteralPath (Join-Path $installRoot $relativePath) -PathType Leaf)) {
            continue
        }
        $destination = [System.IO.Path]::GetFullPath((Join-Path $installRoot $relativePath))
        if (-not $destination.StartsWith($rootPrefix, [System.StringComparison]::OrdinalIgnoreCase)) {
            throw '更新包包含安装目录之外的文件路径。'
        }
        $destinationParent = [System.IO.Path]::GetDirectoryName($destination)
        [System.IO.Directory]::CreateDirectory($destinationParent) | Out-Null
        if (Test-Path -LiteralPath $destination -PathType Leaf) {
            $backup = [System.IO.Path]::GetFullPath((Join-Path $backupRoot $relativePath))
            [System.IO.Directory]::CreateDirectory([System.IO.Path]::GetDirectoryName($backup)) | Out-Null
            Move-Item -LiteralPath $destination -Destination $backup
            $backups.Add([pscustomobject]@{ Original = $destination; Backup = $backup })
        }
        Copy-Item -LiteralPath $source.FullName -Destination $destination
    }

    $updatedProcess = Start-Process -FilePath $installedExecutable `
        -WorkingDirectory $installRoot -PassThru
    Start-Sleep -Milliseconds 1000
    if ($updatedProcess.HasExited) {
        throw '新版本启动后立即退出。'
    }
    try {
        if (Test-Path -LiteralPath $stageRoot) {
            Remove-Item -LiteralPath $stageRoot -Recurse -Force
        }
        if (Test-Path -LiteralPath $backupRoot) {
            Remove-Item -LiteralPath $backupRoot -Recurse -Force
        }
    } catch {
        # Cleanup errors do not invalidate an already running update.
    }
} catch {
    $rollbackErrors = [System.Collections.Generic.List[string]]::new()
    for ($index = $backups.Count - 1; $index -ge 0; --$index) {
        $item = $backups[$index]
        try {
            [System.IO.Directory]::CreateDirectory([System.IO.Path]::GetDirectoryName($item.Original)) | Out-Null
            Move-Item -LiteralPath $item.Backup -Destination $item.Original -Force
        } catch {
            $rollbackErrors.Add($_.Exception.Message)
        }
    }
    $message = "更新未完成，旧版文件已恢复。`n$($_.Exception.Message)"
    if ($rollbackErrors.Count -gt 0) {
        $message += "`n恢复旧文件时遇到错误：" + ($rollbackErrors -join '；')
    }
    Show-UpdateError $message
    if (Test-Path -LiteralPath $installedExecutable -PathType Leaf) {
        try { Start-Process -FilePath $installedExecutable -WorkingDirectory $installRoot } catch { }
    }
}
