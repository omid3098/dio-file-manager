# Installs Dio File Manager for the current Windows user (no administrator rights) and makes it the program
# Windows opens folders with, Win+E included. Run it again to update. The exe is installed only when its SHA-256
# matches the one GitHub lists for it in the release.
#   irm https://github.com/omid3098/dio-file-manager/releases/latest/download/install.ps1 | iex
# To give folders and Win+E back to Explorer:
#   & "$env:LOCALAPPDATA\Programs\Dio File Manager\dio-file-manager.exe" --default-fm off

& {
    $ErrorActionPreference = 'Stop'
    $ProgressPreference = 'SilentlyContinue'   # the progress bar slows the download in Windows PowerShell 5.1
    [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12

    $dir = Join-Path $env:LOCALAPPDATA 'Programs\Dio File Manager'
    $exe = Join-Path $dir 'dio-file-manager.exe'
    $new = "$exe.download"

    # The exe's address and its SHA-256 come from the same release record, so a release published between the two
    # requests cannot pair one release's file with another's digest. The in-app updater checks the same digest.
    $release = Invoke-RestMethod -UseBasicParsing -Uri 'https://api.github.com/repos/omid3098/dio-file-manager/releases/latest' -Headers @{ Accept = 'application/vnd.github+json' }
    $asset = @($release.assets | Where-Object { $_.name -eq 'dio-file-manager.exe' })
    if ($asset.Count -ne 1) { throw "Release $($release.tag_name) has no dio-file-manager.exe." }
    $asset = $asset[0]
    if ("$($asset.digest)" -notmatch '^sha256:([0-9a-fA-F]{64})$') { throw "Release $($release.tag_name) lists no SHA-256 for dio-file-manager.exe, so the download cannot be checked." }
    $sha256 = $Matches[1]

    New-Item -ItemType Directory -Force $dir | Out-Null
    Write-Host "Downloading Dio File Manager $($release.tag_name)..."
    Invoke-WebRequest -UseBasicParsing -Uri $asset.browser_download_url -OutFile $new
    $got = (Get-FileHash -Algorithm SHA256 -LiteralPath $new).Hash
    if ($got -ne $sha256) {
        Remove-Item -LiteralPath $new -Force
        throw "The downloaded dio-file-manager.exe does not match release $($release.tag_name) (SHA-256 $got, expected $sha256). Nothing was installed."
    }

    # A running copy cannot be replaced, but it can be renamed; it keeps running until its window closes.
    if (Test-Path $exe) {
        try { Remove-Item $exe -Force }
        catch {
            $old = Join-Path $dir 'dio-file-manager.old.exe'
            try { Remove-Item $old -Force -ErrorAction SilentlyContinue } catch {}
            if (Test-Path $old) { $old = Join-Path $dir ('dio-file-manager.old-{0:yyyyMMddHHmmss}.exe' -f (Get-Date)) }
            Move-Item $exe $old
        }
    }
    Move-Item $new $exe

    $lnk = Join-Path ([Environment]::GetFolderPath('Programs')) 'Dio File Manager.lnk'
    $shortcut = (New-Object -ComObject WScript.Shell).CreateShortcut($lnk)
    $shortcut.TargetPath = $exe
    $shortcut.WorkingDirectory = $dir
    $shortcut.IconLocation = "$exe,0"
    $shortcut.Save()

    # Not Start-Process -Wait: turning it on leaves a small Win+E helper running, and -Wait would wait for it too.
    $p = Start-Process -FilePath $exe -ArgumentList '--default-fm', 'on' -PassThru -WindowStyle Hidden
    $p.WaitForExit()
    if ($p.ExitCode -ne 0) { throw "Dio File Manager is installed in $dir, but Windows did not take it as the folder program (exit code $($p.ExitCode))." }

    Write-Host "Dio File Manager is installed in $dir and opens folders now. Press Win+E to try it."
    Write-Host "To give folders back to Explorer: & `"$exe`" --default-fm off"
}
