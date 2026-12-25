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
`site/` installs OverSeer from the browser and shows features, apps and these documents. Build both firmwares (`pio run`, then `pio run -e esp32s3`), then:
```powershell
python scripts/build_site.py --serve
```
Open `http://localhost:8000` in Chrome or Edge. Brave needs `brave://flags` > Web Serial. The workflow **Web installer** builds both and publishes the page on GitHub Pages. It starts only by hand.

## Standalone ESP-IDF (`idf.py`)
```powershell
idf.py set-target esp32
idf.py build
idf.py -p COM5 flash monitor
```

## Release Signing (Optional ECDSA P-256)
```powershell
python scripts\sign_release.py --keygen --out-dir keys
python scripts\sign_release.py --key keys\release_priv.pem --bin dist\rl_phantom_24_v2.bin --out dist\rl_phantom_24_v2.bin.sig
```
Keep `release_priv.pem` strictly offline; provision only `release_pub.pem` to `/storage/release_pub.pem`.
