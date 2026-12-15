$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
mingw32-make
if ($LASTEXITCODE) { throw 'Build failed' }
Set-Content boot.log '' -Encoding ascii
$q = Start-Process qemu-system-riscv64 -WindowStyle Hidden -PassThru -ArgumentList '-M virt -m 128M -smp 1 -bios default -display none -monitor none -serial file:boot.log -kernel vantcore.elf'
try {
    for ($i = 0; $i -lt 100; $i++) {
        Start-Sleep -Milliseconds 100
        if (Select-String -Path boot.log -SimpleMatch 'Vantcore: idle' -Quiet) {
            $log = Get-Content boot.log -Raw
            if ($log -notmatch 'Vantcore 0\.2 \| RV64\s+hart 0 \| BSS OK \| DTB magic OK\s+Breakpoint at 0x[0-9a-f]+\s+Breakpoint resumed\s+Timer: 100 ticks\s+Vantcore: idle') {
                throw 'Unexpected boot sequence'
            }
            Get-Content boot.log -Tail 6
            return
        }
        if ($q.HasExited) { break }
    }
    throw 'Boot failed. See boot.log'
} finally {
    if (!$q.HasExited) { $q.Kill(); $q.WaitForExit() }
}
