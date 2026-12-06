<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# Security

[中文](SECURITY.md)

This development port uses a custom kernel and drivers and does not provide the security guarantees of stock Apple hardware. Do not store sensitive data on it.

- An unlocked bootloader is required. The combined image defaults to AVB NONE; signing with a local key does not establish Apple's hardware chain of trust.
- The [board configuration](boards/erhai/board.toml) uses development boot policy (`lp-sip0=2`, `lp-sip1=1`), disables Apple CTRR and supplies a placeholder boot manifest hash. Full SIP, sealed boot and Apple secure boot protection cannot be claimed.
- Kernel collections and trust caches are assembled locally to admit project drivers and graphics components. Ad-hoc signed arm64 programs are supported. Retaining AMFI parameters neither restores the stock trust chain nor means every AMFI check is disabled.
- The default desktop recipe logs in automatically as `erhai` with the initial password `yzddmr6`. Set a unique password through a private recipe before deployment and protect build outputs containing the account seed.
- There is no Secure Enclave. LocalAuthentication credential checks, such as the System Settings unlock dialog, run in Apple's AppleCredentialManager in its software mode (`acm_fastsim=1`) inside the kernel, without hardware isolation. The in-kernel `AppleKeyStore` provides only the system keybag needed for `bluetoothd` to persist paired link keys, deriving its wrapping key from `/chosen/unique-chip-id` (the unsealed device identity in `IDENTITY.BIN` on the ESP); this is equivalent to software-only protection without hardware sealing or anti-replay, and paired Bluetooth devices must be re-paired after reinstalling or changing the device identity. User keybags remain absent, so the per-user data-protection keychain, passkeys and SecureToken are unsupported. The in-kernel `SoftwareAES` per-device wrapping keys served to `AppleImage4` and `FairPlayIOKit` (selectors `0x8a4`, `0x899`, and `0x89c`) are likewise derived from `/chosen/unique-chip-id`, providing software-only local state wrapping without SEP hardware isolation or shared GID content keys; changing the device identity invalidates local FairPlay/ADI state.
- FileVault is unsupported. Read-only system volumes and dedicated-partition write rules prevent accidental writes; they do not encrypt data at rest. USB debugging and kernel logs expose system information; connect only trusted hosts.

`tools/build boot`, `tools/build desktop` and `tools/build bundle` pass `piano-usb-shell=0 piano-usb-hid=0` by default, disabling the USB root shell and remote HID injection. The single `--development` option enables both; the root shell has no authentication and must only be connected to trusted hosts. An existing Data shell service is gated by the boot argument; development seeds must also include the `pianousb-shell` userland service. USB networking and the kernel diagnostic console remain available; this does not disable all USB debugging.

## Reporting

Report vulnerabilities in project code through this repository's private vulnerability reporting on GitHub (Security → Report a vulnerability). Do not post exploit details, credentials or private device data in public issues. No response deadline is promised.

Include the affected source commit, a minimal reproducer and impact, removing account, calibration and key material. Coordinate disclosure after a fix is available.
