# BUILD_INSTRUCTIONS.md

## Build, Merge & Verify (Windows PowerShell)
```powershell
git clone <address of this repository> OverSeer
cd OverSeer
.\scripts\build_and_flash.ps1
```

After a change in `firmware/core/web_ui/page` run `python scripts/build_web_page.py` (with `pip install zopfli` the page takes 1 KB less flash), after one in `monitor` run `python scripts/build_monitor.py`. `scripts/host_tests.py` reports outdated files.

## Build, Flash & Monitor (`COM5`)
```powershell
.\scripts\build_and_flash.ps1 -Port COM5 -Flash -Monitor
```

## Web installer
`site/` installs OverSeer from the browser and shows features, apps and these documents. Build all four firmwares, one after the other: `pio run`, then with `-e esp32s3`, `-e headless` and `-e headless_s3`. Then:
```powershell
python scripts/build_site.py --serve
```
Open `http://localhost:8000` in Chrome or Edge. Brave needs `brave://flags` > Web Serial. The workflow **Web installer** builds them and publishes the page on GitHub Pages. It starts only by hand.

## Standalone ESP-IDF (`idf.py`)
```powershell
idf.py set-target esp32
idf.py build
idf.py -p COM5 flash monitor
```

## Boards without a screen
```powershell
pio run -e headless -t upload --upload-port COM5      # ESP32, 4 MB
pio run -e headless_s3 -t upload --upload-port COM5   # ESP32-S3, 16 MB
```
More: [Boards without a screen](HEADLESS.md). `scripts/release.py --all-boards` adds the update files for these boards and the ESP32-S3 to a release.

## Release Signing (Optional ECDSA P-256)
```powershell
python scripts\sign_release.py --keygen --out-dir keys
python scripts\sign_release.py --key keys\release_priv.pem --bin dist\rl_phantom_24_v2.bin --out dist\rl_phantom_24_v2.bin.sig
```
Keep `release_priv.pem` strictly offline; provision only `release_pub.pem` to `/storage/release_pub.pem`.
