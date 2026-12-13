param([string]$Exe = "$PSScriptRoot\..\..\out\Pixflash.exe", [string]$Data = "$PSScriptRoot\..\work\hw")
$ErrorActionPreference = 'Stop'
$Exe = (Resolve-Path $Exe).Path; $Data = (Resolve-Path $Data).Path
$vhd = Join-Path $env:TEMP "pixflash_test.vhd"
$script:fails = 0
function Check($name, $ok, $info = '') { if ($ok) { Write-Host "PASS  $name $info" } else { Write-Host "FAIL  $name $info" -ForegroundColor Red; $script:fails++ } }
function Pix([string[]]$a) {
    $o = Join-Path $env:TEMP "pixflash_out.txt"
    $p = Start-Process -FilePath $Exe -ArgumentList $a -Wait -PassThru -NoNewWindow -RedirectStandardOutput $o
    $script:last = Get-Content $o -Raw -Encoding UTF8
    return $p.ExitCode
}
function SameHash($a, $b) { (Get-FileHash $a -Algorithm SHA256).Hash -eq (Get-FileHash $b -Algorithm SHA256).Hash }

if (Test-Path $vhd) { Remove-Item $vhd -Force }
"create vdisk file=`"$vhd`" maximum=512 type=expandable`nselect vdisk file=`"$vhd`"`nattach vdisk" | Set-Content "$env:TEMP\pix_dp.txt" -Encoding ASCII
diskpart /s "$env:TEMP\pix_dp.txt" | Out-Null
Start-Sleep 2
$disk = (Get-Disk | Where-Object { $_.Location -eq $vhd }).Number
Write-Host "test VHD = disk $disk"
try {
    $rc = Pix @('--list', '--all'); Check 'list' ($rc -eq 0 -and $last -match "disk $disk\s+VHD")
    $rc = Pix @('--list'); Check 'list hides fixed/virtual disks' ($last -notmatch "disk $disk\s")
    $rc = Pix @('--write', "$Data\t.img", "$disk", '--all'); Check 'refuses without --yes' ($rc -eq 3)
    $rc = Pix @('--write', "$Data\t.img", '99', '--all', '--yes'); Check 'unknown disk' ($rc -eq 2)
    $rc = Pix @('--write', "$Data\missing.img", "$disk", '--all', '--yes'); Check 'missing image' ($rc -eq 2)
    $rc = Pix @('--write', "$Data\big.img.xz", "$disk", '--all', '--yes'); Check 'image larger than drive' ($rc -eq 5)
    foreach ($img in 't.img', 't.img.gz', 't.img.xz', 't.zip') {
        $rc = Pix @('--write', "$Data\$img", "$disk", '--all', '--yes'); Check "write $img" ($rc -eq 0 -and $last -match 'Verification passed')
        $bk = Join-Path $env:TEMP 'pix_bk.img'; Remove-Item $bk -ErrorAction SilentlyContinue
        $rc = Pix @('--backup', "$disk", $bk, '--all', '--yes')
        Check "read back $img" ($rc -eq 0 -and (SameHash "$Data\t.img" $bk))
        Remove-Item $bk -ErrorAction SilentlyContinue
    }
    $rc = Pix @('--format', "$disk", '--all', '--yes')
    $vol = Get-Partition -DiskNumber $disk | Get-Volume
    Check 'wipe + FAT32' ($rc -eq 0 -and $vol.FileSystem -eq 'FAT32')
    $chk = (chkdsk "$($vol.DriveLetter):" 2>&1) -join "`n"
    Check 'chkdsk clean' ($LASTEXITCODE -eq 0) "(exit $LASTEXITCODE)"
    $busy = [IO.File]::Open("$($vol.DriveLetter):\busy.txt", 'Create', 'ReadWrite', 'ReadWrite')
    $rc = Pix @('--write', "$Data\t.img.xz", "$disk", '--all', '--yes')
    $busy.Dispose()
    Check 'write while a file on the drive is open' ($rc -eq 0 -and $last -match 'Verification passed')
    $rc = Pix @('--format', "$disk", '--all', '--yes')
    $rc = Pix @('--write', "$Data\win.iso", "$disk", '--all', '--yes')
    $vol = Get-Partition -DiskNumber $disk | Get-Volume
    $root = "$($vol.DriveLetter):\"
    $okFiles = (Test-Path "$root\EFI\BOOT\BOOTX64.EFI") -and ((Get-Item "$root\SOURCES\INSTALL.ESD").Length -eq 30000000)
    Check 'ISO -> FAT32 files' ($rc -eq 0 -and $okFiles)
    Check 'ISO detached' (-not (Get-DiskImage -ImagePath "$Data\win.iso").Attached)
    $rc = Pix @('--hash', "$Data\t.img"); $sha = (Get-Content "$Data\t.sha").Trim()
    Check 'sha-256' ($rc -eq 0 -and $last -match $sha)
    $p = Start-Process -FilePath $Exe -PassThru
    Start-Sleep 4
    $alive = -not $p.HasExited
    if ($alive) { Stop-Process -Id $p.Id -Force }
    Check 'GUI starts and keeps running' $alive
} finally {
    "select vdisk file=`"$vhd`"`ndetach vdisk" | Set-Content "$env:TEMP\pix_dp.txt" -Encoding ASCII
    diskpart /s "$env:TEMP\pix_dp.txt" | Out-Null
    Remove-Item $vhd, "$env:TEMP\pix_dp.txt", "$env:TEMP\pixflash_out.txt" -Force -ErrorAction SilentlyContinue
}
if ($fails) { Write-Host "$fails test(s) failed" -ForegroundColor Red; exit 1 } else { Write-Host "all tests passed" -ForegroundColor Green }
