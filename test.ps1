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
            Get-Content boot.log -Tail 3
            return
        }
        if ($q.HasExited) { break }
    }
    throw 'Boot failed. See boot.log'
} finally {
    if (!$q.HasExited) { $q.Kill(); $q.WaitForExit() }
}
