param(
    [string]$Port = "COM5",
    [switch]$Flash,
    [switch]$Monitor
)
$pio = "$HOME\.pio-venv\Scripts\pio.exe"
$py  = "$HOME\.pio-venv\Scripts\python.exe"
if (-not (Test-Path $pio)) { $pio = "pio" }
if (-not (Test-Path $py))  { $py = "python" }
Push-Location (Split-Path $PSScriptRoot -Parent)
& $pio run
if ($LASTEXITCODE -ne 0) { Pop-Location; exit $LASTEXITCODE }
New-Item -ItemType Directory -Force -Path dist | Out-Null
& $py -m esptool --chip esp32 merge-bin -o dist\OverSeer-Merged.bin --flash-mode dio --flash-freq 40m --flash-size 4MB `
    0x1000 .pio\build\cyd_2432s024r_phase1\bootloader.bin `
    0x8000 .pio\build\cyd_2432s024r_phase1\partitions.bin `
    0xe000 .pio\build\cyd_2432s024r_phase1\ota_data_initial.bin `
    0x10000 .pio\build\cyd_2432s024r_phase1\firmware.bin
& $py scripts\host_tests.py
if ($Flash) {
    & $py -m esptool --chip esp32 --port $Port --baud 460800 write-flash 0x0 dist\OverSeer-Merged.bin
}
if ($Monitor) {
    & $pio device monitor -p $Port -b 115200
}
Pop-Location
