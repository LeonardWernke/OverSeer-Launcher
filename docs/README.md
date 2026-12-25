# Documents

New here? Start with the [manual](USER_MANUAL.md). The project overview is in the [main README](../README.md).

## Use it

| Document | Content |
| :--- | :--- |
| [Manual](USER_MANUAL.md) | Screens, settings, web page and first start |
| [Features](FEATURES.md) | Everything it can do, limits and what is tested |
| [Apps and signing](APPS_AND_SLOTS.md) | Ways to install, large apps, app data |
| [Remote access](REMOTE_ACCESS.md) | Reach the web page from outside your home, connect two boards |
| [Boards without a screen](HEADLESS.md) | Install, first setup and commands over USB |
| [Live screen for apps](APP_LINK.md) | Build OverSeer Link into your own app |
| [Known issues](KNOWN_ISSUES.md) | Limits and open problems |
| [Changes](CHANGELOG.md) | What each version added and fixed |

## Privacy and security

| Document | Content |
| :--- | :--- |
| [Privacy](PRIVACY.md) | Everything that leaves the board |
| [Security model](SECURITY_MODEL.md) | What is protected, and what is not |
| [Security controls](SECURITY_ARCHITECTURE.md) | The protections in the code |
| [Update key](KEY_PROVISIONING.md) | Create, trust, replace and remove the signing key |

## How it works

| Document | Content |
| :--- | :--- |
| [Architecture](ARCHITECTURE.md) | Overview of the system |
| [Boot](BOOT_ARCHITECTURE.md) | Boot sequence and return from apps |
| [Boot steps in the code](BOOT_RECOVERY.md) | Start order in `main.c` and the health check |
| [Recovery](RECOVERY_SYSTEM.md) | Rollback and crash-loop handling |
| [Flash layout](PARTITION_LAYOUT.md) | Partitions and app space |
| [Storage](SD_STORAGE_ARCHITECTURE.md) | Storage tiers and the SD card |
| [Launcher updates](FIRMWARE_UPDATE_SYSTEM.md) | Update check and install |
| [Update transactions](OTA_TRANSACTION_SYSTEM.md) | How an interrupted update is resolved |
| [Boards and pins](HARDWARE_COMPATIBILITY.md) | Supported boards and how they are found |
| [Bootloader](BOOTLOADER.md) | Why the official ESP-IDF bootloader is used |

## Build, test and release

| Document | Content |
| :--- | :--- |
| [Building](BUILD_INSTRUCTIONS.md) | Build, flash and run the web installer |
| [Releases](FIRMWARE_RELEASE_GUIDE.md) | Build, sign and publish a release |
| [Update repository](REPOSITORY_CONFIGURATION.md) | Set where the board looks for updates |
| [Hardware drills](HARDWARE_DRILLS.md) | Update and power-loss tests on a board |
| [Vault checklist](VAULT_BOARD_TEST.md) | Board test of the secrets vault |
| [Roadmap](ROADMAP.md) | What comes next |

## Old reports

| Document | Content |
| :--- | :--- |
| [Development status](DEVELOPMENT_STATUS.md) | State of version 2.0.0 |
| [Testing report](TESTING_REPORT.md) | Tests of version 2.0.0 |
