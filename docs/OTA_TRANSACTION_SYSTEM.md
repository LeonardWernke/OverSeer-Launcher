# OTA_TRANSACTION_SYSTEM.md — OverSeer

## Pure Logic + NVS Persistence
- **Pure host-testable logic:** `firmware/core/update_manager/ota_txn_logic.h/.c` (zero ESP-IDF deps, tested by `tests/test_core_logic.c`).
- **NVS persistence wrapper:** `firmware/core/update_manager/ota_txn.h/.c` (`rlp_txn/txn`, magic `0x5254584E`, CRC32).

## State Machine (`rlp_txn_state_t`)
```text
IDLE
  -> REQUESTED
  -> DOWNLOADING
  -> DOWNLOADED
  -> HASH_VERIFIED
  -> SIGNATURE_VERIFIED
  -> READY_TO_INSTALL
  -> INSTALLING
  -> PENDING_VERIFY
  -> HEALTH_CHECK
  -> COMMITTED
```
Failure / recovery transitions:
- `REQUESTED..INSTALLING` -> `ABORTED` (validation failure, bad hash/sig/revoked key, cancel, or power loss before slot flip; running slot untouched).
- `PENDING_VERIFY | HEALTH_CHECK` -> `ROLLED_BACK` (critical offline health gate failure, user rollback, or bootloader auto-rollback on unconfirmed reset).

## Power-Loss Recovery (`rlp_txn_recover`)
- If `state` is `INSTALLING` and `esp_ota_get_state_partition()` **is** `PENDING_VERIFY` -> slot was already switched before power loss -> advances to `PENDING_VERIFY` with no error text, re-seals CRC32, and lets `main.c` proceed to `HEALTH_CHECK` and `COMMITTED`.
- If `state` is `REQUESTED..READY_TO_INSTALL`, or `INSTALLING` when **not** `PENDING_VERIFY` -> transitions to `ABORTED` (`"Interrupted by reset/power loss"`), re-seals CRC32.
- If `state` is `PENDING_VERIFY` or `HEALTH_CHECK` and `esp_ota_get_state_partition()` is **not** `PENDING_VERIFY` -> bootloader reverted the image -> transitions to `ROLLED_BACK`.
- Invalid CRC32 or unknown state resets safely to `IDLE` without crashing boot.
