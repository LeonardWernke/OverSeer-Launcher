# Flash layout (4 MB)

Default table: `partitions/partitions_overseer_4mb.csv`

| Partition | Type | Offset | Size | Purpose |
| :--- | :--- | :---: | :---: | :--- |
| `nvs` | data / nvs | `0x009000` | 16 KB | Settings, Wi-Fi, keys, the app space plan |
| `phy_init` | data / phy | `0x00D000` | 4 KB | Radio calibration |
| `otadata` | data / ota | `0x00E000` | 8 KB | Which slot starts next |
| `ota_0` | app | `0x010000` | 1344 KB | The launcher |
| `seerfs` | data / spiffs | `0x160000` | 64 KB | The launcher's own files: logs, settings backup, update key |
| `ota_1` | app | `0x170000` | 2624 KB | App space |

## App space

An installed app may need its own data partitions. The launcher then writes a new table in which `ota_1` gets shorter and up to three data partitions follow it, up to the end of flash.

- Data is laid out from the end of the space, so its place is known before the app length is.
- A partition that ships with files keeps its full size. An empty one shrinks when space is short, and is left out below 64 KB.
- The last 20 KB (`0x3FB000`) are the app's own `nvs` partition. Its place never changes, so an updated app finds its settings. The launcher's partition at `0x009000` is then called `seernvs` in the table; the launcher finds it by its address. An app without data files that needs these 20 KB gets them, and shares the launcher's `nvs` as before.
- App partitions come before `seerfs` in the table, because apps open the first SPIFFS partition they find.

## Layout for a large app

| Partition | Offset | Size | Purpose |
| :--- | :---: | :---: | :--- |
| `seernvs`, `phy_init`, `otadata` | `0x009000` | 28 KB | As above |
| `ota_0` | `0x010000` | up to 3884 KB | The app. Its first 1408 KB (to `0x170000`) take turns with the launcher |
| data partitions | end at `0x3DB000` | | The app's data. Never below `0x170000`, so a switch does not touch them |
| `nvs` | `0x3DB000` | 20 KB | The app's settings |
| `seerfs` | `0x3E0000` | 64 KB | The launcher's files, moved here while this layout is in use |
| `ota_1` | `0x3F0000` | 64 KB | The loader (`loader/`), and in the last two sectors its description of both files |

The table stays the same whether the launcher or the app is in flash. The loader has the project name `overseer`, so the bootloader treats it as the launcher and RESET leads to it. It writes a program, reads it back, and selects it as the last step. If power fails before that, it starts again and restores the launcher.

`scripts/build_loader.py` builds the loader into `loader_image.h`. The installer writes it to flash together with a large app.

## Power loss while the table is written

1. The plan is stored in NVS first, then the table sector is written and read back.
2. The bootloader (version 3) checks the table at every start. If it is damaged, or its checksum entry is missing, it writes the default table and starts the launcher.
3. The launcher compares the table with the stored plan and finishes the change.

If the stored plan is gone, the launcher takes it from the table.

## Older layouts

`scripts/migrate_layout.py` moves a board from `partitions_dual_ota_4mb.csv` or `partitions_launcher_4mb.csv` over USB, once. It makes a full backup first and keeps the settings and the launcher's files.
