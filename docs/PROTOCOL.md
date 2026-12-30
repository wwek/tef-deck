# Protocol Compatibility Specification

**English** | [简体中文](PROTOCOL.zh.md)

This document specifies the wire protocol implemented by TEF Deck's shared C++17 core (`core/include/tefconsole/protocol/protocol.h`, `core/src/protocol/protocol.cpp`, and `core/src/engine/controller.cpp`). Every command and response listed below corresponds directly to the active implementation.

---

## 1. Transport & Authentication Layer

All transports exchange newline-delimited ASCII lines (`\n`; trailing `\r` is stripped on receipt). To protect host and mobile clients against malformed or noisy peers, `parseLine()` enforces strict input bounds: lines containing `NUL` (`\0`) are dropped, lines over `2048` bytes are truncated to `Raw` events, token/field parsing is capped at `64` items, and the receive line accumulator clears if an unterminated stream exceeds `4096` bytes.

### 1.1 USB CDC / Serial vs. XDR-GTK TCP

| Aspect | USB CDC / Serial (`Serial` / Android `UsbQueue`) | XDR-GTK TCP (`XdrTcp`) |
| :--- | :--- | :--- |
| **Default parameters** | `115200` baud, `8N1` (configurable baud) | Default TCP port `7373` (supports `host:port` and `[IPv6]:port`) |
| **Authentication** | None (direct local hardware link) | 16-byte `salt` challenge + 40-hex `SHA-1(salt + password)` |
| **Startup handshake** | Client sends `x`, firmware replies `OK` | Auth completes first; Owner sends `x` → `OK`; Guest (`a1`) enters `Ready` directly |
| **Graceful disconnect** | Closes port/USB interface | Sends single non-blocking `X\n` (`writeNoWait`, 0 ms wait) before closing socket |
| **Auto-reconnect** | Disabled (manual or USB re-attach) | Optional exponential backoff: `1000 ms` → `30000 ms` (clamped `20..60000 ms`) |
| **Health & stall detection** | OS read error disconnects immediately | Connect/stage timeout `5000 ms` (`200..30000 ms`); stream stall timeout `6000 ms` (`500..60000 ms`) |
| **Encryption** | Local USB cable | **Plaintext TCP** (use Tailscale / WireGuard / SSH tunnel over public networks; see [SECURITY.md](../SECURITY.md)) |

### 1.2 XDR-GTK TCP Session & Auth State Machine

```text
Disconnected
   │ connectTcp()
   ▼
Connecting ──(TCP connect + RTT measured)──► Authenticating (WaitSalt → WaitAuth)
   │                                              │
   │                                              ├── server sends "a0" ──► AuthFailed (circuit breaker: NO auto-reconnect)
   │                                              ├── server sends "a1" ──► Ready [Guest read-only; no "x" sent]
   │                                              └── server accepts hash ──► Handshaking (client sends "x")
   │                                                                               │
   │                                                                               ▼ server replies "OK"
   │                                                                             Ready [Owner; auto-sends "@CAP" once]
   │
   ◄──(disconnect / "X" / stop)───────────────────┴──(read error or 6 s stall)──► Reconnecting (1s → 2s → ... → 30s)
```

Key protocol behaviors implemented in `RadioController::tcpSessionLoop()`:

1. **Salt Challenge (`WaitSalt`)**:
   - Accepts a salt line of `8..64` printable non-whitespace ASCII characters (`0x21..0x7E`), excluding protocol tokens (`a0`, `a1`, `OK`, `X`). Standard `xdrd` and `tef6686-esp32-idf` emit a 16-character salt.
   - **Owner mode**: computes lowercase 40-hex `SHA-1(salt + password)` (`protocol::xdrTcpAuthHash`) and sends it followed by `\n`. The hash and password are **never written to logs**.
   - **Guest-only mode**: sends 40 zeros (`0000000000000000000000000000000000000000\n`) to request read-only access without transmitting a password.
2. **Auth Rejection Circuit Breaker (`a0`)**:
   - Receiving `a0` immediately transitions `conn_phase` to `AuthFailed`, closes the socket, and **disables automatic reconnection** so invalid credentials never hammer the server.
3. **Guest Read-Only Mode (`a1`)**:
   - Receiving `a1` sets `auth_role = Guest` and transitions directly to `Ready` without sending `x` (because `xdrd` does not forward `x` for guest sessions).
   - `RadioController::sendCommand()` blocks all outbound commands except `x` and `X`, `startScan()` returns `false`, and Desktop/Android UIs lock write controls while continuing to render live S-meter, RDS, and status telemetry.
   - **Idle Guest Stall Exemption**: when `auth_role == Guest` and `online_auth == 0` (reported via `o0,<guest>`), the tuner is idle and sends no continuous signal stream; TEF Deck exempts this state from the `6000 ms` stall-reconnect watchdog.
4. **Online User Count (`o<auth>,<guest>`)**:
   - Parsed into `state.online_auth` and `state.online_guest` and displayed in the connection status pill.
5. **RTT & Log Redaction**:
   - Initial RTT is measured on TCP connect (`connectRttMs()`) and refined using the `x` → `OK` handshake round-trip.
   - Outbound sensitive lines are redacted before hitting the diagnostic log ring buffer: `NP,<pw>` logs as `NP,<redacted>` and `WF,<ssid>,<pw>` logs as `WF,<ssid>,<redacted>`.

---

## 2. Per-Command Compatibility Matrix

Legend:
- **✅ Supported** — natively implemented and expected on this target family.
- **🟡 Partial / Variant** — supported on some builds/modes or uses a narrower parameter range.
- **❌ Unsupported** — not part of this target family's protocol; ignored or returns an error.

### 2.1 Session, Auth & Control Framing

| Wire Token | Direction | Parameters / Format | Standard XDR-GTK / `xdrd` | FMDX / PE5PVB | `tef6686-esp32-idf` (Extended `@CAP` / V3) | Fallback / Notes |
| :--- | :---: | :--- | :---: | :---: | :---: | :--- |
| `x` | TX | Start / reset session | ✅ | ✅ | ✅ | Sent on Serial connect and XDR TCP Owner auth; not sent for TCP Guest. |
| `OK` | RX | Session established | ✅ | ✅ | ✅ | Transitions controller to `Ready`; triggers one-shot `@CAP` probe (Owner only). |
| `X` | TX / RX | Graceful disconnect | ✅ | ✅ | ✅ | Sent best-effort (`writeNoWait`) when closing an active XDR TCP session. |
| `<salt>` | RX | 8–64 printable ASCII (std 16 B) | ✅ (`xdrd`) | 🟡 (TCP builds) | ✅ (XDR TCP) | Triggers SHA-1 auth response in `WaitSalt` stage. |
| `<40-hex>` | TX | `SHA-1(salt + password)` or `0`×40 | ✅ (`xdrd`) | 🟡 (TCP builds) | ✅ (XDR TCP) | Never logged. |
| `a0` | RX | Auth rejected | ✅ (`xdrd`) | 🟡 (TCP builds) | ✅ (XDR TCP) | Trips `AuthFailed` circuit breaker; stops auto-reconnect. |
| `a1` | RX | Guest read-only granted | ✅ (`xdrd`) | 🟡 (TCP builds) | ❌ (not yet multi-user) | Locks write controls and `startScan`; telemetry remains live (`xdrd` guest sessions). |
| `o<auth>,<guest>` | RX | Connected owner & guest counts | ✅ (`xdrd`) | 🟡 (TCP builds) | ✅ (XDR TCP) | `o0,*` exempts Guest sessions from the 6 s stall watchdog. |
| `x` | TX | State refresh (`requestStateDump`) | ✅ | ✅ | ✅ | Replaces unsafe `M?`/`T?` queries (which trigger `M0` FM reset on legacy firmware using `atoi("?")==0`). |
| `E_<err>` | RX | Protocol error string | ❌ | 🟡 | ✅ | Surfaced to `state.last_error` and diagnostic log. |

### 2.2 Tuning, Mode & Fine Control

| Wire Token | Direction | Parameters / Format | Standard XDR-GTK / `xdrd` | FMDX / PE5PVB | `tef6686-esp32-idf` (Extended `@CAP` / V3) | Fallback / Notes |
| :--- | :---: | :--- | :---: | :---: | :---: | :--- |
| `M<0..5>` | TX / RX | `0`=FM, `1`=AM (`2..5` legacy variants) | ✅ (`0..1`) | ✅ (`0..1`, some `2..5`) | ✅ (`0..1`; use `@MODE` for SSB/SAM/NFM) | `setDemodSmart()` / `setBandSmart()` send `@MODE`/`@BAND` when `@CAP` is present and automatically degrade to `M0`/`M1` on standard firmware. |
| `T<khz>` / `T<khz>,<fine>` | TX / RX | Frequency in kHz (optional fine/step) | ✅ (`T<khz>`) | ✅ | ✅ | `tuneSmartHz()` / `tuneSmartKhz()` send `@TUNE` when `@CAP` is present and degrade to `T<khz>` on non-`@CAP` peers. |
| `E<fine_10hz>` | TX / RX | Fine tune offset in `10 Hz` units (signed int) | ❌ | 🟡 | ❌ | Legacy single-letter variant (use `@TUNE` on V3 firmware). |
| `L<0\|1>` | TX / RX | SSB AGC speed (`0`=slow, `1`=fast) | ❌ | ❌ | ❌ (use `@SSB_AGC`) | `setSsbAgcSmart()` sends `@SSB_AGC` when `@CAP` is present and falls back to `L0`/`L1` otherwise. |
| `O<ppm>` | TX / RX | Reference crystal calibration in PPM | ❌ | 🟡 | ❌ | Legacy single-letter variant. |
| `N<hz>` | TX / RX | Narrow CW/RTTY/BFO pitch (`200..5000 Hz`) | ❌ | ❌ | ❌ | Legacy single-letter variant. |

### 2.3 Bandwidth, Filters, RF & Audio Controls

| Wire Token | Direction | Parameters / Format | Standard XDR-GTK / `xdrd` | FMDX / PE5PVB | `tef6686-esp32-idf` (Extended `@CAP` / V3) | Fallback / Notes |
| :--- | :---: | :--- | :---: | :---: | :---: | :--- |
| `W<bw>` | TX / RX | IF bandwidth (`0`=Auto, Hz value per mode table) | ✅ | ✅ | ✅ | FM: `56k..311k` + narrow `28k..48k`; AM/NFM: `1.8k..17k`; SSB: `200..2700`; SAM: `3k..8k`. |
| `F<idx>` | TX / RX | Filter index | 🟡 | ✅ | ✅ | Echoed into `state.filter_index`. |
| `Y<vol>` | TX / RX | Volume (`0..100`) | ✅ | ✅ | ✅ | Standard XDR-GTK audio volume. |
| `D<0\|1\|2>` | TX / RX | FM de-emphasis (`0`=50 µs, `1`=75 µs, `2`=Off) | ✅ | ✅ | ✅ | Standard XDR-GTK de-emphasis. |
| `A<0..3>` | TX / RX | RF AGC threshold (`0..3`) | ✅ | ✅ | ✅ | Standard XDR-GTK AGC control. |
| `B<0\|1\|2>` | TX / RX | Audio output (`0`=Auto stereo, `1`=Forced mono, `2`=MPX) | ✅ (`0..1`) | ✅ | ✅ | MPX (`2`) depends on firmware/hardware output path. |
| `Q<sq>` | TX / RX | Squelch threshold | ✅ | ✅ | ✅ | Standard squelch level. |
| `Z<ant>` | TX / RX | Antenna input (`0..3`) | ✅ | ✅ | ✅ | Multi-antenna switching where hardware supports it. |
| `G<eq><ims>[<nr>]` | TX / RX | 2 or 3 binary digits: EQ, IMS, optional NR (`0`/`1`) | ✅ (`G<eq><ims>`) | ✅ | ✅ (`G<eq><ims>`) | Parser accepts both 2-digit standard `G01` and 3-digit `G011` with NR; `tef6686-esp32-idf` accepts 2-digit `G<eq><ims>`. |
| `V<db>` | TX / RX | Alignment offset (`0..36 dB`, rounded to 6 dB steps) | ✅ (`V0` ack) | 🟡 | ✅ | `V0` emits `Alignment`; non-zero emits `AlignmentValue`. |
| `I<ms>` | TX / RX | Signal quality push interval (`31..1000 ms`) | ✅ (`I<ms>`) | 🟡 | ✅ | Note: values `1..30` map to `scan_sensitivity` (see §2.4). |

### 2.4 Band Scan & Seek

| Wire Token | Direction | Parameters / Format | Standard XDR-GTK / `xdrd` | FMDX / PE5PVB | `tef6686-esp32-idf` (Extended `@CAP` / V3) | Fallback / Notes |
| :--- | :---: | :--- | :---: | :---: | :---: | :--- |
| `Sa<from_khz>` | TX | Scan start frequency (kHz) | ✅ | ✅ | ✅ | Sent as part of `startScan()` sequence. |
| `Sb<to_khz>` | TX | Scan end frequency (kHz) | ✅ | ✅ | ✅ | Sent as part of `startScan()` sequence. |
| `Sc<step_khz>` | TX | Scan step size (kHz) | ✅ | ✅ | ✅ | Sent as part of `startScan()` sequence. |
| `Sw<bw_hz>` | TX | Scan IF bandwidth (Hz) | ✅ | ✅ | ✅ | Sent when `bandwidth_hz >= 0`. |
| `Sf<code>` / `Sz<ant>` | TX | Scan filter code / scan antenna | ✅ | 🟡 | ✅ | Optional scan configuration wrappers. |
| `S` / `Sm` | TX | Start single (`S`) or repeat (`Sm`) scan | ✅ | ✅ | ✅ | Blocked in Guest mode (`a1`). |
| `<empty>` + `x` | TX | Stop active scan / seek | ✅ | ✅ | ✅ | `stopScan()` sends an empty line followed by `x` for cross-firmware compatibility. |
| `UB` / `UE` | RX | Scan sweep begin / end markers | 🟡 | ✅ | ❌ | `UB` resets sweep points unless Max-Hold is enabled; for firmware that emits batched `U...` without `UB`/`UE`, non-repeat scans auto-clear `scan_active` after the `U...` line. |
| `U<f>=<lvl>[,...]` | RX | Scan data points (`freq_khz=level_dbf`, comma-separated) | ✅ | ✅ | ✅ | Supports single-point and batched multi-point `U` lines; capped at `16384` points. |
| `C1` / `C2` / `C0` | TX / RX | Seek down (`C1`), seek up (`C2`), seek done (`C0`) | ❌ | 🟡 | ✅ | Inbound `C1`/`C2` sets `seeking = true`; `C0` clears it. |
| `H` / `H<0\|1>` | TX / RX | Auto-squelch query/toggle | ❌ | 🟡 | ✅ | Echoed to `auto_squelch_enabled`. |
| `I<1..30>` | TX / RX | Scan sensitivity (`1..30`) | ❌ | 🟡 | ✅ | Disambiguated from quality interval (`31..1000 ms`) by numeric range. |
| `J` / `J<0\|1>` | TX / RX | DX scan mode query/toggle | ❌ | 🟡 | ✅ | Echoed to `dx_scan_enabled`. |
| `K<0..30>` | TX / RX | Scan hold time (`0..30`) | ❌ | 🟡 | ✅ | Echoed to `scan_hold`. |

### 2.5 Signal Quality Telemetry & RDS

| Wire Token | Direction | Parameters / Format | Standard XDR-GTK / `xdrd` | FMDX / PE5PVB | `tef6686-esp32-idf` (Extended `@CAP` / V3) | Fallback / Notes |
| :--- | :---: | :--- | :---: | :---: | :---: | :--- |
| `S<flag><lvl>,<wam>,<usn>,<bw>` | RX | `flag`: `s`=stereo, `m`=mono, `S`=stereo (forced mono), `M`=forced mono; `lvl` in dBf; optional `wam`, `usn`, `bw` | ✅ | ✅ | ✅ | Core S-meter & quality telemetry across all three ecosystems. |
| `P<PPPP>` | RX | 4-hex RDS PI code | ✅ | ✅ | ✅ | Feeds `RdsDecoder::setPi()` and RDS history. |
| `R<BBBB><CCCC><DDDD><EE>` | RX | Legacy 14-hex RDS group (blocks B/C/D + error byte) | ✅ | ✅ | ✅ | Standard XDR-GTK RDS format. |
| `R<AAAA><BBBB><CCCC><DDDD><EE>` | RX | Extended 18-hex RDS group (blocks A/B/C/D + error byte) | 🟡 | ✅ | ❌ (emits 14-hex) | TEF Deck automatically handles both 14-hex and 18-hex RDS groups. |

### 2.6 Extended V3 `@` Namespace (`tef6686-esp32-idf` / Extended XDR)

All `@` commands belong to the Extended XDR V3 namespace. Standard `xdrd` and non-extended FMDX/PE5PVB builds do not implement them (marked `❌`).

| Wire Token | Direction | Parameters / Format | Standard XDR-GTK / `xdrd` | FMDX / PE5PVB | `tef6686-esp32-idf` (Extended `@CAP` / V3) | Notes |
| :--- | :---: | :--- | :---: | :---: | :---: | :--- |
| `@CAP` | TX / RX | Query / reply `key=value,...` capability map | ❌ | ❌ | ✅ | Auto-sent once after `OK` (Owner only); see §3. |
| `@MODE,<demod>` | TX / RX | `wfm`, `am`, `usb`, `lsb`, `cw`, `rtty`, `psk`, `sam`, `nfm` | ❌ | ❌ | ✅ | Unified demodulator selection. |
| `@MODE,disc[,<profile>]` / `@MODE,iq[,<bw>]` | TX / RX | Switch to discriminator or raw IQ path | ❌ | ❌ | ✅ | Used by raw signal / DRM30 workflows. |
| `@DISC,<profile>` | TX / RX | `off`, `auto`, `nfm12`, `nfm17`, `fm28`, `fm32`, `fm36`, `fm42`, `fm48` | ❌ | ❌ | ✅ | Discriminator audio profile control. |
| `@IQ,<mode>[,...]` | TX / RX | `off`, `lowif12[,<bw>]`, `offset,<hz>[,<bw>]`, `iq0[,<bw>]` | ❌ | ❌ | ✅ | RX parses `fmt=`, `fs=`, `center=`, `offset=`, `bw=`, `experimental=`, `draft=`. `fmt=real_if` / `lowif12` routes to `SignalMode::DiscIf`. |
| `@SIG,<path>[,...]` | RX | `off`, `disc`, `if12`, `iq` with `fmt=real_af\|real_disc\|real_if\|complex_iq,fs=,center=,bw=,draft=` | ❌ | ❌ | ✅ | Orthogonal baseband metadata echo: `real_if`/`real_disc` auto-route to `SignalMode::DiscIf`; only `complex_iq` routes to `SignalMode::Iq40k`. |
| `@BAND,<band>[,<hz>]` | TX / RX | `FM`, `LW`, `MW`, `SW`, `OIRT`, `AIR` | ❌ | ❌ | ✅ | RX optionally reports resulting frequency in Hz. |
| `@TUNE,<freq_hz>` | TX / RX | Exact 1 Hz tuning | ❌ | ❌ | ✅ | Updates both `freq_hz` and `freq_khz`. |
| `@FILTER,am:<n>` / `@FILTER,fm:<bw_khz>` | TX / RX | Custom AM filter choice / FM custom bandwidth | ❌ | ❌ | ✅ | Parser also accepts comma-separated `@FILTER,am,<n>`. |
| `@BW,<hz>` | TX / RX | Direct IF bandwidth in Hz | ❌ | ❌ | ✅ | Updates `bandwidth` and `bandwidth_hz`. |
| `@STEP,<hz>` | TX / RX | Tuning step in Hz (e.g. `8333` for Airband) | ❌ | ❌ | ✅ | Updates `step_hz` and `step_khz`. |
| `@MUTE_TUNE,<0\|1>` | TX / RX | `1`=keep audio unmuted while tuning, `0`=mute | ❌ | ❌ | ✅ | Updates `no_mute_tuning`. |
| `@SSB_AGC,<slow\|fast>` | TX / RX | Also parses `0`/`1` on RX | ❌ | ❌ | ✅ | Updates `ssb_agc_fast` and `ssb_agc`. |
| `@SAM_SIDE,<both\|usb\|lsb>` | TX / RX | Also parses `0`/`1`/`2` on RX | ❌ | ❌ | ✅ | Synchronous AM sideband selector. |
| `@POLAR,<0\|1\|mono>` | TX / RX | `0`=off, `1`=stereo, `mono`/`2`=mono | ❌ | ❌ | ✅ | Polarity / stereo-blend control. |
| `@FMSI[,0\|1]` | TX / RX | Query or toggle FMSI (TEF6688/6689) | ❌ | ❌ | ✅ | Requires `fmsi_unlocked=1` in `@CAP` on hardware. |
| `@DECODER,<mode>[,<rtty>,<rev>,<pitch>]` | TX / RX | Firmware-side decoder control (`off` omits extra args) | ❌ | ❌ | ✅ | Optional on-device decoder bridge. |
| `@DEC,<mode>,<text>` | RX | Firmware-side decoded text line | ❌ | ❌ | ✅ | Appended to `state.decoder_text` (not spammed into protocol log). |
| `@ERR,<reason>` | RX | Extended command error | ❌ | ❌ | ✅ | Logged as `device @ERR: <reason>` and stored in `last_error`. |

### 2.7 Diagnostics & USB-Only Firmware Management Commands

These commands exist in `core/include/tefconsole/protocol/protocol.h` specifically for local USB administration of `tef6686-esp32-idf` hardware. They are **not** standard XDR-GTK / FMDX commands and are **disabled in XDR TCP UI mode** (`is_tcp` guard).

| Category | Wire Tokens | Standard XDR-GTK / `xdrd` | FMDX / PE5PVB | `tef6686-esp32-idf` (USB CDC) | Security / Notes |
| :--- | :--- | :---: | :---: | :---: | :--- |
| **Diagnostics & Version** | `V?` (status dump), `VQ` (debug snapshot), `VI` (version info) | ❌ | ❌ | ✅ | Disabled in Desktop XDR TCP tab (`is_tcp`). |
| **Audio & Hardware Config** | `AI`, `AD`, `AS,<profile>` (clear: `AS,`), `TI`, `TS,<xtal>` (clear: `TS,`) | ❌ | ❌ | ✅ | Local board/crystal/audio profile setup. |
| **Auth & Settings Storage** | `PI`, `PR`, `SI`, `SR` | ❌ | ❌ | ✅ | Local NVS settings & password reset. |
| **Wi-Fi Provisioning** | `WI`, `WE,<mode>`, `WM,<mode>`, `WF,<ssid>,<pw>`, `WC` | ❌ | ❌ | ✅ | `WF,...` password is **redacted** in protocol logs (`WF,<ssid>,<redacted>`). |
| **Bluetooth Provisioning** | `BI`, `BE,<0\|1>` | ❌ | ❌ | ✅ | Local BLE toggle. |
| **XDR TCP Server Admin** | `NI`, `NE,<0\|1>`, `NP,<pw>`, `NT,<port>` | ❌ | ❌ | ✅ | `NP,...` password is **redacted** in protocol logs (`NP,<redacted>`). |
| **Network Audio & RTSP** | `OI`, `OE,<0\|1>`, `OH,<host>`, `OP,<port>`, `OT,<0\|1>`, `RI`, `RE,<0\|1>`, `RP,<port>` | ❌ | ❌ | ✅ | Local remote-audio stream provisioning. |

---

## 3. `@CAP` Capability Negotiation & Graceful Degradation

### 3.1 Auto-Discovery Flow

1. Immediately after a session transitions to `session_ready == true` (on receiving `OK`), `RadioController` sends `@CAP` **exactly once** per connection — **except** in XDR TCP Guest (`a1`) mode, where no write commands are transmitted.
2. TEF Deck supports both **Protocol v1 multi-line segmented `@CAP`** (preferred, <220 B per line) and **legacy single-line `@CAP`**:
   - **`@CAP,proto=1,fw=...,board=...,chip=...,patch=...,rtc=...`**: clears stale capabilities and begins incremental multi-line merge (`has_capabilities` stays `false` until `@CAP,END`).
   - **`@CAP,rx,...` / `@CAP,sig,...` / `@CAP,net,...`**: incrementally merged into `RadioState` without clearing prior lines. Unknown group names and unknown keys are silently ignored for forward compatibility.
   - **`@CAP,END`**: finalizes the block and sets `state.has_capabilities = true`.
   - **Legacy single-line `@CAP,version=...,...`** (no `proto=` and no group token): parsed in one shot and sets `state.has_capabilities = true` immediately.

| `@CAP` Group / Key | Type | Meaning |
| :--- | :---: | :--- |
| Header: `proto`, `fw`/`version`, `board`, `chip`/`chip_model`, `patch`/`chip_version`, `rtc` | int / string | Protocol revision (`proto=1`), firmware version, board ID, chip model/patch, and RTC chip |
| `rx`: `bands`, `demod`, `feat`, `am_flt`, `fm_flt` | pipe-list / int | Supported bands (`air`, `oirt`, ...), demods (`usb`/`lsb`/`sam`/`nfm`), features (`fmsi_unlocked`/`fmsi_locked`/`mpx`/`polar`/`dec`), and AM/FM filter counts |
| `sig`: `i2s`, `fs`, `paths`, `disc`, `iq_draft`, `iq_off`, `iq_bw` | `0\|1` / int / pipe-list | Digital I2S audio (`i2s=0\|1`, omitted → `TriState::Unknown`), sample rate (`48000`), baseband paths (`af\|disc\|if12\|iq40`), disc profiles, draft IQ flags, offsets, and bandwidths |
| `net`: `http_port`, `audio_http`, `audio_ws`, `rtsp_port`, `rtp_push`, `rtp_port`, `rtp_fmt` | int / string / `0\|1` | Self-described companion network audio endpoints; TEF Deck builds HTTP Pull URLs from `http_port` + `audio_http` instead of hardcoding `/audio` |

### 3.2 Graceful Degradation on Standard Firmware & `xdrd`

When connecting to `xdrd`, `PE5PVB/TEF6686_ESP32`, or any standard XDR-GTK / FMDX serial bridge:

1. **Silent `@CAP` Non-Response**: If the peer ignores `@CAP` (or returns an unrecognized line), `state.has_capabilities` remains `false`. TEF Deck does **not** treat a missing `@CAP` reply as an error and keeps the session `Ready` in pure standard XDR-GTK / FMDX mode.
2. **Automatic Smart Command Fallback**: `RadioController::tuneSmartHz()`, `tuneSmartKhz()`, `setBandSmart()`, `setDemodSmart()`, and `setSsbAgcSmart()` automatically emit `@TUNE` / `@BAND` / `@MODE` / `@SSB_AGC` only when `has_capabilities == true`, and transparently fall back to standard `T<khz>` / `M0` / `M1` / `L0-L1` when `has_capabilities == false`. Tuning, band/mode switching, favorites, quick presets, band scan (`Sa/Sb/Sc/Sw/S/Sm` + `U*`), S-meter telemetry (`S*`), and RDS (`P*`/`R*`) all work out of the box without `@CAP`.
3. **Transport & Role Guardrails**:
   - In **XDR TCP** mode, USB-only firmware administration controls (`V?`/`VQ`/`VI`/`WI`/`BI`/`NI`/etc.) are disabled in the UI so remote sessions never emit local-only hardware admin commands.
   - In **Guest (`a1`)** mode, `@CAP` is skipped and all write commands (and `startScan`) are blocked in `RadioController::sendCommand()` before reaching the socket.
   - Unrecognized inbound responses are safely parsed as `WireEvent::Type::Raw` without crashing or corrupting state.

---

## Related Documentation

- [docs/CAPABILITIES.md](CAPABILITIES.md) — Feature comparison across USB vs. XDR TCP and all 10 built-in digital decoders
- [docs/ARCHITECTURE.md](ARCHITECTURE.md) — `core/` / `app/` / `android/` layering & threading model
- [SECURITY.md](../SECURITY.md) — XDR TCP plaintext threat model, Tailscale/VPN/SSH guidance, credential storage & log redaction
