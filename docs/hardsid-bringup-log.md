# HardSID 4U bring-up log (macOS)

A run-by-run record of what was tried on the real unit, written so that a kernel panic
leaves a trail: **each run's plan is written and synced here before the run**, and the
tool journals every call to `build/hardsid-bringup/logs/` with `F_FULLFSYNC` before
making it. After a panic, the last `BEGIN` line without an `END` names the call.

- Unit: HardSID 4U (on loan), 6581 in sockets 1–3, 8580 in socket 4, on a USB-C hub.
- Host: Mac mini (Mac14,3), macOS 26.6.2 (25G83), arm64.
- Tool: `tools/hardsid_probe/iokit_stage.c` (IOKit directly, one call per step; it never
  writes to the unit). Build line in its header.
- Background: `docs/hardsid-usb.md`, "The claim panics macOS".

## Run 0 — 2026-10-10 17:11 — `hardsid_probe open` (libusb 1.0.30)

- **Result: kernel panic** (data abort in IOUSBHostFamily, far 0x3).
- Last user-space call: `GetEndpointPropertiesV3`, after `GetPipePropertiesV3` returned,
  inside `libusb_claim_interface` (`darwin_usb.c:274`). Which pipe isn't known.
- So with libusb these had already worked: open, set configuration, interface open,
  `GetNumEndpoints`, and at least one `GetPipePropertiesV3`.

## Run 1 — 2026-10-10 — `iokit_stage --upto 3`

- **Plan**: find the unit, create the device plug-in, read the cached descriptors
  (ids and the configuration descriptor through `GetConfigurationDescriptorPtr`). No
  open, no device request, nothing sent.
- **Why**: get the real endpoint descriptors (are the isochronous ones odd?).
- **Risk**: low; libusb did the same at start-up in run 0 before the claim.
- **Journal**: `build/hardsid-bringup/logs/run1.log`
- **Result**: (pending)
