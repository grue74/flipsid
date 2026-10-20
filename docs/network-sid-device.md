# Network SID Device (NetSID) protocol – implementation notes

Notes for potential future NetSID support in flipSID. Covers what the protocol is, how to implement either side of it, and the gotchas found in the spec and existing implementations.

## What it is

The Network SID Device protocol lets a SID player (the client) send timestamped SID register writes over a TCP socket to a "device" (the server). The server can be a software emulator or real hardware. The server owns the playback clock and plays from a queue, and the client keeps the queue filled.

- Transport: TCP, default port **6581**.
- Originally defined by Ken Händel and Antti S. Lankila for JSidplay2 / JSidDevice (2007). Wilfred Bos (ACID64) is credited on later versions.
- Current documented versions: **V4** (JSidplay2 spec, also mirrored in the acid64c repo) and **V5** (referenced by the acid64c README).

## Ecosystem

### Clients (players that speak NetSID)
- **ACID 64 Player Pro** (Windows): https://www.acid64.com/
- **acid64c** console player (Windows, Rust, GPLv3, uses the closed `acid64pro.dll`). Host option `-hs{host}`, default `localhost`: https://github.com/WilfredC64/acid64c
- **JSidplay2**: engine `NETSID`, `--NetSIDDevHost` / `--NetSIDDevPort`, default `127.0.0.1:6581`.

### Servers (device implementations)
| Project | Type | Notes |
|---|---|---|
| JSidDevice (JSidplay2) | Software, Java | Reference implementation. GUI (`jsiddevice.sh`) and console (`jsiddevice-console.sh`) versions. |
| SID-Device (WilfredC64/sid-device) | Software, Rust + Tauri, reSID 1.0, GPLv3 | Cross-platform, also runs on Raspberry Pi. Good second reference. |
| idunSID (idun-project/idunSID) | Fork of SID-Device | Runs on the idun-cartridge and can drive the **real SID in the C64**. |
| SidPi / sidpiserver (papawattu/SidPi) | Raspberry Pi GPIO + real 6581 | Old, marked work-in-progress (2016). Needed a Windows `netsh portproxy` hack to forward ACID64's localhost connection. |
| Net-SID (GiR-Zippo/Net-SID) | FPGA (Cyclone IV) | Tagged `netsid`. Compatibility with this exact protocol is **unverified**. |

## Wire format

### Request
```
offset  size  field
0       1     command      (u8)
1       1     sid number   (u8)   – meaning depends on command
2       2     data length  (u16)  – bytes of payload following the header
4       n     data
```
- Minimum packet is 4 bytes. Maximum is 64 KB plus the header.
- Recommended: about 1 KB packets containing **no more than ~1 ms of events**. Larger packets increase client/server desync and jitter.

### Response
Every request gets exactly one response:
- **OK**: accepted, and the client can discard it. No data.
- **BUSY**: *nothing* in this command was accepted because the queue is full. Retry later (about 1 ms is suggested). No data.
- **READ** + 1 byte: the register value from a read.
- **VERSION** + 1 byte: the protocol version.
- **COUNT** + 1 byte: the number of configurations.
- **INFO** + model byte + name string: the configuration info.

> TODO when implementing: confirm the numeric response codes and the byte order of multi-byte fields against the JSidplay2 `netsiddev` source or SID-Device source. The spec page doesn't state them explicitly.

## Commands

| # | Name | SID # | Payload | Returns | Notes |
|---|---|---|---|---|---|
| 0 | FLUSH | ignored | none | OK | Drops all queued data and stops audio. Follow with a reset because SID state is unpredictable afterwards. |
| 1 | TRY_SET_SID_COUNT | = count wanted | none | BUSY until audio quiescent, then OK | |
| 2 | MUTE | target | 2 bytes: voice (0–3), 0/1 | OK | **Bypasses the queue** and takes effect immediately. Voice 3 (digi) only from V3 onward. |
| 3 | TRY_RESET | – | 1 byte: volume register value | BUSY until quiescent, then OK | Resets all SIDs. |
| 4 | TRY_DELAY | target | u16 cycles (0 not allowed) | BUSY if queue is full, else OK | Advances time with no writes, so audio is generated during silence. |
| 5 | TRY_WRITE | target | N × 4 bytes: u16 delay (cycles before write), u8 reg (0x00–0x1f), u8 value | BUSY / OK | The main data path. |
| 6 | TRY_READ | target | 4n+3 bytes: n writes, then u16 delay + u8 reg | BUSY / READ+value | The writes are processed first, then the read. |
| 7 | GET_VERSION | ignored | none | VERSION+byte | |
| 8 | TRY_SET_SAMPLING | ignored | 1 byte: 0 = pure decimator, 1 = low-pass decimator | BUSY until quiescent, then OK | Emulation only. |
| 9 | (TRY_)SET_CLOCKING | ignored | 1 byte: 0 = PAL, 1 = NTSC | BUSY until quiescent, then OK | |
| 10 | GET_CONFIG_COUNT | ignored | none | COUNT + (max valid config + 1) | |
| 11 | GET_CONFIG_INFO | config index | none | INFO + model (0 = 6581, 1 = 8580) + name | See the string format gotcha below. |
| 12 | SET_SID_POSITION | target | 1 byte: −100 (left) … 100 (right) | OK | Stereo panning. Mixer only. |
| 13 | SET_SID_LEVEL | target | 1 byte signed, centibels | OK | Mixer only. |
| 14 | (TRY_)SET_SID_MODEL | target | 1 byte: config index 0…count−1 | OK | Chooses one of the GET_CONFIG_INFO entries. |
| 15 | SET_DELAY | target | 1 byte: output delay in ms | OK | V4. |
| 16 | SET_FADE_IN | ignored | u32 ms | BUSY until quiescent, then OK | V4. Client sends it at the start of the tune. |
| 17 | SET_FADE_OUT | ignored | u32 ms | BUSY until quiescent, then OK | V4. Client must send it **when the fade point is reached**, because only the client knows the song length. |
| 18 | SET_SID_HEADER | ignored | ≥124 bytes: PSID/RSID header | OK | V4. Optional, for "now playing" display. |

### Version history
- **V1**: FLUSH, TRY_SET_SID_COUNT, MUTE, TRY_RESET, TRY_DELAY, TRY_WRITE, TRY_READ, GET_VERSION. Eight fixed "SID devices", where bit 0 selects 6581/8580, bit 1 PAL/NTSC, and bit 2 resample/decimate.
- **V2**: request/response framing. Adds TRY_SET_SAMPLING, TRY_SET_CLOCKING, GET_CONFIG_COUNT, GET_CONFIG_INFO, SET_SID_POSITION, SET_SID_LEVEL, TRY_SET_SID_MODEL.
- **V3**: mute of voice 3 (digi channel).
- **V4**: SET_DELAY, SET_FADE_IN, SET_FADE_OUT, SET_SID_HEADER.
- **V5**: referenced by acid64c. Get the delta from the acid64c repo before implementing.

## Implementing as a server (flipSID acting as a device)

1. Listen on TCP 6581 (make it configurable). Bind to all interfaces if LAN use is wanted.
2. For each connection, read a 4-byte header, then `length` bytes. Dispatch on the command and always send exactly one response.
3. Keep a per-SID **event queue of (cycle timestamp, reg, value)**. The audio thread consumes it at the C64 clock rate (PAL 985248 Hz, NTSC 1022727 Hz), using its own clock as master.
4. Answer TRY_WRITE / TRY_DELAY / TRY_READ with **BUSY** when the queue is full. "Full" should be judged by both event count and how far the queued time runs ahead of playback. Never partially accept: BUSY means the whole command was rejected.
5. Report the configurations you support through GET_CONFIG_COUNT / GET_CONFIG_INFO (for example `0: 6581`, `1: 8580`).
6. Commands with no meaning for the backend (sampling, pan, level, delay, fade, and model on a fixed real chip) should still return the expected response, so clients don't stall.

## Implementing as a client (flipSID playing to a device)

1. Connect and send GET_VERSION. Feature-gate V3/V4 commands on the result.
2. GET_CONFIG_COUNT, then GET_CONFIG_INFO per index, to find models. Select one with SET_SID_MODEL. Set the SID count and clocking (these may return BUSY, so retry).
3. TRY_RESET, then stream TRY_WRITE packets holding about 1 ms of events each, with delays in C64 cycles since the previous event. Use TRY_DELAY to cover gaps longer than 65535 cycles or silent stretches.
4. On BUSY, wait about 1 ms and resend the *same* packet unchanged.
5. On stop or seek: FLUSH, then TRY_RESET.

## Gotchas

- **One request in flight.** Each command waits for its response, so throughput is roughly one packet per round trip. With ~1 ms packets, sustained real-time playback needs RTT under ~1 ms. That's fine on localhost and wired LAN, but Wi-Fi can fall behind. The spec says nothing about pipelining, so don't assume servers allow it.
- **Delay field is only 16 bits.** A gap over 65535 cycles (~66 ms PAL) has to be split into several TRY_DELAY commands, and TRY_DELAY with 0 is invalid.
- **Reads are slow by design.** A TRY_READ result belongs to a point in time after everything already queued, so a correct server can only answer once playback reaches it. Read latency therefore equals queue depth. Avoid reads in the hot path, or accept stale values (OSC3/ENV3 tricks and some RSIDs depend on reads).
- **Wrong payload length is "undefined behaviour"** according to the spec. Servers should validate lengths themselves and clients should never send extra bytes.
- **INFO string format is inconsistent in the spec.** One place says a zero-padded 20-byte UTF-8 name, another says ISO-8859-1, up to 255 characters plus a null byte. Parse leniently: read up to the null byte or the end of the packet.
- **Command names are inconsistent** (TRY_SET_CLOCKING vs SET_CLOCKING, TRY_SET_SID_MODEL vs SET_SID_MODEL). The numbers are what's on the wire.
- **Configuration commands return BUSY until audio is quiescent.** SID count, reset, sampling, clocking and fades all need a retry loop, not a single call.
- **MUTE is not queued**, unlike almost everything else. It applies immediately, out of order with the queued writes.
- **FLUSH leaves SIDs in an unknown state**, so always reset after it.
- **Fade-out timing is the client's job.** The server can't know song length.
- **Register range is 0x00–0x1f per SID number**, so multi-SID is addressed by the SID number field, not by $D420/$D500-style addresses. Map player addresses to SID indices on the client.
- **The spec is split across V4 and V5 documents.** Treat the JSidplay2 and SID-Device sources as the real reference for byte order, response codes and V5 additions.
- **ACID64 connects to `localhost` by default**, and older setups needed port forwarding to reach a remote device (SidPi used `netsh interface portproxy`). acid64c now has `-hs{host}`, so check whether the ACID64 GUI also takes a remote host before assuming it does.

## References

- JSidplay2 – Network SID Device spec: https://haendel.ddns.net/~ken/netsiddev.html
- JSidplay2 spec source (asciidoc): https://sourceforge.net/p/jsidplay2/code/HEAD/tree/trunk/jsidplay2/src/main/asciidoc/netsiddev.adoc
- Network SID Device V4 (HTML, acid64c repo): https://htmlpreview.github.io/?https://github.com/WilfredC64/acid64c/blob/master/docs/network_sid_device_v4.html
- SID-Device: https://github.com/WilfredC64/sid-device
- acid64c: https://github.com/WilfredC64/acid64c
- ACID 64 Player: https://www.acid64.com/
- idunSID: https://github.com/idun-project/idunSID
- SidPi: https://github.com/papawattu/SidPi
- Net-SID (Cyclone IV): https://github.com/GiR-Zippo/Net-SID
