$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
mingw32-make vantcore.Image mqpro
if ($LASTEXITCODE) { throw 'Build failed' }
foreach ($name in 'vantcore','vantcore-mqpro') {
    $data = [IO.File]::ReadAllBytes("$PWD/$name.Image")
    $entry = if ($name -eq 'vantcore') {'80200000'} else {'40200000'}
    $symbols = riscv64-unknown-elf-nm "$name.elf"
    if (!($symbols -match "^0*$entry T _start$") -or
        [BitConverter]::ToUInt32($data,0) -ne 0x0400006f -or
        [BitConverter]::ToUInt64($data,8) -ne 0x200000 -or
        [BitConverter]::ToUInt64($data,16) -ne $data.Length -or
        [BitConverter]::ToUInt32($data,32) -ne 2 -or
        [BitConverter]::ToUInt32($data,56) -ne 0x05435352) {
        throw "Invalid entry or header in $name"
    }
    Write-Output "$name header OK"
}

function Test-VantcoreBoot($image, $ram) {
    Set-Content boot.log '' -Encoding ascii
    $q = Start-Process qemu-system-riscv64 -WindowStyle Hidden -PassThru -ArgumentList "-M virt -m $ram -smp 1 -bios default -display none -monitor none -serial file:boot.log -kernel $image"
    try {
        for ($i = 0; $i -lt 100; $i++) {
            Start-Sleep -Milliseconds 100
            if (Select-String -Path boot.log -SimpleMatch 'vantcore>' -Quiet) {
                $log = Get-Content boot.log -Raw
                if ($log -notmatch 'Vantcore 0\.6\.3\.1 \| RV64 \| QEMU virt\s+hart 0 \| BSS OK \| DTB magic OK\s+Breakpoint at 0x[0-9a-f]+\s+Breakpoint resumed\s+Timer: 100 ticks\s+Physical pages: OK\s+Sv39: translation OK\s+Round robin: (?:[AB] ){6}\s+Isolation: (?:B ){3}\s+U-mode: OK\s+Disk: unavailable\s+Type help for commands\.\s+vantcore>') {
                    throw 'Unexpected boot sequence'
                }
                Get-Content boot.log -Tail 12
                return
            }
            if ($q.HasExited) { break }
        }
        throw 'Boot failed. See boot.log'
    } finally {
        if (!$q.HasExited) { $q.Kill(); $q.WaitForExit() }
    }
}
Test-VantcoreBoot vantcore.elf 8M
Test-VantcoreBoot vantcore.Image 128M

Test-VantcoreBoot vantcore.elf 512M
