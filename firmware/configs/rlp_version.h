#pragma once

#ifndef RLP_FW_VERSION
#define RLP_FW_VERSION            "2.0.0"
#endif

#define RLP_FW_MAJOR              2
#define RLP_FW_MINOR              0
#define RLP_FW_PATCH              0

#ifndef RLP_FW_BUILD_NUM
#define RLP_FW_BUILD_NUM          200
#endif

#ifndef RLP_FW_CHANNEL
#define RLP_FW_CHANNEL            "stable"
#endif

#ifndef RLP_MIN_BOOTLOADER_MAJOR
#define RLP_MIN_BOOTLOADER_MAJOR  1
#endif

#define RLP_BOOTLOADER_MAJOR      1
#define RLP_BOOTLOADER_MINOR      0

#define RLP_CONFIG_SCHEMA_VER     4
#define RLP_MAX_BOOT_FAILURES     3

/* Unconfigured by default — never point to the separate RLPhantom24 Arduino repo! */
#define RLP_DEFAULT_REPO_OWNER    ""
#define RLP_DEFAULT_REPO_NAME     ""
#define RLP_DEFAULT_REPO_BRANCH   "main"
#define RLP_DEFAULT_CHECK_MIN     60
