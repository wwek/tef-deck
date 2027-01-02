# Protocol Compatibility Specification

**English** | [简体中文](PROTOCOL.zh.md)

This document specifies the wire protocol implemented by TEF Deck's shared C++17 core (`core/include/tefconsole/protocol/protocol.h`, `core/src/protocol/protocol.cpp`, and `core/src/engine/controller.cpp`). Every command and response listed below corresponds directly to the active implementation.

---

## 1. Transport & Authentication Layer

All transports exchange newline-delimited ASCII lines (`\n`; trailing `\r` is stripped on receipt). To protect host and mobile clients against malformed or noisy peers, `parseLine()` enforces strict input bounds: lines containing `NUL` (`\0`) are dropped, standard non-`U` lines over `2048` bytes are truncated to `Raw` events, token/field parsing on non-`U` commands is capped at `64` items, and the receive line accumulator clears if an unterminated non-`U` stream exceeds `4096` bytes. For Layer A `U` spectrum sweep lines (`U<freq>=<level>,...`), a dedicated streaming comma parser allows up to `65536` bytes per line (`65536`-byte RX buffer limit) and `8192` points per line so full 206-point / 411-point FM sweeps and wide AM/SW/AIR sweeps never truncate.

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
   - Outbound sensitive lines are redacted before hitting the diagnostic log ring buffer: `NP,<pw>` → `NP,<redacted>`, `WF,<ssid>,<pw>` → `WF,<ssid>,<redacted>`, `@SYS,tcp,pass,<pw>` / `@SYS,tcp,password,<pw>` (plus `pwd`/`psk`/`secret` variants) → `<prefix>,<redacted>`, and `@SYS,wifi,sta,<ssid>,<pw>` → `@SYS,wifi,sta,<ssid>,<redacted>`.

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
| `M<0\|1>` | TX / RX | `0`=FM, `1`=AM | ✅ | ✅ | ✅ | `setDemodSmart()` / `setBandSmart()` send `@MODE`/`@BAND` in Extended mode and fall back to `M0`/`M1` in Standard XDR mode. |
| `T<khz>` / `T<khz>,<fine>` | TX / RX | Frequency in kHz | ✅ (`T<khz>`) | ✅ | ✅ | `tuneSmartHz()` / `tuneSmartKhz()` send `@TUNE` in Extended mode and fall back to `T<khz>` in Standard XDR mode. |
| `E<num>`, `L`, `N`, `O` | — | Retired ghost single-letter commands | ❌ | ❌ | ❌ | Removed per clean-slate XDR spec (`E_<err>` error RX remains supported). |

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
| `G<eq><ims>` | TX / RX | Strictly 2 binary digits: EQ and IMS (`0`/`1`) | ✅ (`G<eq><ims>`) | ✅ | ✅ (`G<eq><ims>`) | 3-digit `G<eq><ims><nr>`, `GDFU`, and `G?` are rejected. |
| `V<db>` | TX / RX | Alignment offset (`0..36 dB`, rounded to 6 dB steps) | ✅ (`V0` ack) | 🟡 | ✅ | `V0` emits `Alignment`; non-zero emits `AlignmentValue`. |
| `I<ms>` | TX / RX | Signal quality push interval (`31..1000 ms`) | ✅ (`I<ms>`) | 🟡 | ✅ | Strictly `31..1000 ms`; legacy `I<1..30>` dual semantics are removed. |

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
| `U<f>=<lvl>[,...]` | RX | Scan data points (`freq_khz=level_dbf`, comma-separated) | ✅ | ✅ | ✅ | Streaming parser up to `65536` bytes / `8192` points per line (`16384` total points); legacy `UB`/`UE` framing is retired and treated as `Raw`. |
| `C1` / `C2` / `C0` | TX / RX | Seek down (`C1`), seek up (`C2`), seek done (`C0`) | ❌ | 🟡 | ✅ | Inbound `C1`/`C2` sets `seeking = true`; `C0` clears it. |
| `H` / `H<0\|1>` | TX / RX | Auto-squelch query/toggle | ❌ | 🟡 | ✅ | Echoed to `auto_squelch_enabled`; non-numeric arguments are treated as `Raw`. |
| `J` / `J<0\|1>` | TX / RX | DX scan mode query/toggle | ❌ | 🟡 | ✅ | Echoed to `dx_scan_enabled`; non-numeric arguments are treated as `Raw`. |
| `K<0..30>` | TX / RX | Scan hold time (`0..30`) | ❌ | 🟡 | ✅ | Echoed to `scan_hold`. |

### 2.5 Signal Quality Telemetry & RDS

| Wire Token | Direction | Parameters / Format | Standard XDR-GTK / `xdrd` | FMDX / PE5PVB | `tef6686-esp32-idf` (Extended `@CAP` / V3) | Fallback / Notes |
| :--- | :---: | :--- | :---: | :---: | :---: | :--- |
| `S<flag><lvl>,<wam>,<usn>,<bw>` | RX | `flag`: `s`=stereo, `m`=mono, `S`=stereo (forced mono), `M`=forced mono; `lvl` in dBf; optional `wam`, `usn`, `bw` | ✅ | ✅ | ✅ | Core S-meter & quality telemetry across all three ecosystems. |
| `P<PPPP>` | RX | 4-hex RDS PI code | ✅ | ✅ | ✅ | Feeds `RdsDecoder::setPi()` and RDS history. |
| `R<BBBB><CCCC><DDDD><EE>` | RX | Legacy 14-hex RDS group (blocks B/C/D + error byte) | ✅ | ✅ | ✅ | Standard XDR-GTK RDS format. |
| `R<AAAA><BBBB><CCCC><DDDD><EE>` | RX | Extended 18-hex RDS group (blocks A/B/C/D + error byte) | 🟡 | ✅ | ❌ (emits 14-hex) | TEF Deck automatically handles both 14-hex and 18-hex RDS groups. |

### 2.6 Layer B Clean Slate `@` Namespace (7 Core + Optional)

All `@` commands belong to the orthogonal Layer B `@` namespace. Standard `xdrd` and PE5PVB v3.0.0 builds do not implement them (marked `❌`), and TEF Deck automatically stays in `Standard XDR` mode without emitting `@` commands when `@CAP` times out (`400 ms`) or returns `@ERR,unknown`.

| Wire Token | Direction | Parameters / Format | Standard XDR-GTK / `xdrd` | FMDX / PE5PVB | Extended (`@CAP,proto=1`) | Notes |
| :--- | :---: | :--- | :---: | :---: | :---: | :--- |
| `@CAP` | TX / RX | 5-line `proto=1` segmented snapshot + `@CAP,END` | ❌ | ❌ | ✅ | Auto-sent once after `OK` (Owner only); RTT-aware timeout (`max(400 ms, min(2*RTT + 150 ms, 3000 ms))` on TCP, `400 ms` on serial/USB) falls back to `Standard XDR`. |
| `@INFO` | TX / RX | `band=,mode=,freq=,bw=,sig=,fmt=,draft=[,stage=]` | ❌ | ❌ | ✅ | Auto-sent once after `@CAP,END`; dynamic runtime snapshot (request-response only). |
| `@BAND,<band>[,<hz>]` | TX / RX | `FM`, `LW`, `MW`, `SW`, `OIRT`, `AIR` | ❌ | ❌ | ✅ | Disambiguates `OIRT` vs `FM` and `AIR` vs extended `FM`. |
| `@MODE,<demod>` | TX / RX | `wfm`, `am`, `usb`, `lsb`, `cw`, `rtty`, `psk`, `sam`, `nfm` | ❌ | ❌ | ✅ | Pure demod only (`@MODE,iq` / `@MODE,disc` retired and rejected as `Raw`). |
| `@TUNE,<freq_hz>` | TX / RX | Full-range 1 Hz tuning (AM `5k..32.766M`, FM/VHF/UHF `46..327.1M`) | ❌ | ❌ | ✅ | Rated bands show no badge; out-of-band frequencies display a subtle non-blocking `EXT` badge + sub-band label (`10m Ham`, `2m VHF`, `UHF Mil`, etc.). |
| `@BW,<hz>` | TX / RX | Direct IF bandwidth in Hz (`0`=auto) | ❌ | ❌ | ✅ | `setBandwidthSmart()` sends `@BW,<hz>` in Extended mode and `W<hz>` in Standard XDR mode. |
| `@SIG,<kind>[,...]` | TX / RX | `off` \| `disc,<profile>` \| `if[,<bw_khz>]` \| `iq,<mem\|zero_if\|offset6\|offset8\|offset12>[,<bw_khz>]` | ❌ | ❌ | ✅ | Sole unified audio/I2S baseband routing entry (retired legacy audio `@IQ` / `@DISC` / `@FILTER`). Open `bw_khz` comes from `@CAP` `sig_bw`. RX echo uses `tap=`, `fmt=`, `fs=`, `center=`, `bw=`, `draft=`. Example for STM32 DSP-memory IQ over TEF I2S → USB UAC: `@SIG,iq,mem,tap=i2s_mem,fmt=complex_iq,fs=48000,center=0,bw=40000,draft=1` (auto-routes host to Iq40k; when older firmware omits `tap=`, host infers `tap=i2s_mem` by default). |
| `@IQ,<op>[,...]` | TX / RX | TX: `read[,<pairs>]` \| `stream[,<blocks>]` \| `stop`; RX: `meta,seq=...,tap=dsp_ring,...` / `data,<seq>,<chunk>,<hex>` / `END,<seq>` / `stream,end,ok=...,failed=...,elapsed_ms=...,avg_block_ms=...,blocks=...` | ❌ | ❌ | ✅ | Control-plane in-band DSP Ring IQ direct read (`tap=dsp_ring`, 128 I/Q pairs per block with inter-block time gaps). Works without an I2S / USB UAC audio interface; requires non-WFM demod with `@SIG,off`. |
| `@DIAG` | TX / RX | Optional `LOCAL_ADMIN` diagnostics snapshot | ❌ | ❌ | ✅ | Replaces retired `V?`/`VQ` UI calls; disabled on XDR TCP (`is_tcp`). |
| `@SYS,<domain>,<op>[,...]` | TX | Optional `LOCAL_ADMIN` USB admin | ❌ | ❌ | ✅ | `@SYS,tcp,pass,` / `@SYS,tcp,password,` / `pwd` / `psk` / `secret` and `@SYS,wifi,sta,` passwords are strictly redacted in logs. |
| `@OPT,<key>[,<val>]` | TX / RX | Unified optional runtime parameter entry (not persisted to NVS; use `@SYS` for persistent settings): `step,<hz>` \| `mute_tune,<0\|1>` \| `ssb_agc,<slow\|fast>` \| `sam_side,<both\|usb\|lsb>` \| `polar,<0\|1\|mono>` \| `fmsi[,<0\|1>]` \| `decoder,<off\|cw\|rtty\|psk>[,<rtty_mode>,<rev>,<pitch>]`; echo `@OPT,<key>,<applied_val>`; async decoder text push `@OPT,decoder_text,<mode>,<text>` (case-insensitive key, control chars stripped) | ❌ | ❌ | ✅ | Single consolidated runtime option command (`polar` gated by `feat=polar`, `fmsi` gated by `feat=fmsi`, `decoder`/`decoder_text` gated by `feat=dec`); disabled in Standard XDR mode. `@OPT,step` is only sent for supported fine steps (`0`, `10`, `100`, `1000`, `8330`, `8333` Hz). |
| `@ERR,<code>[,<detail>]` | RX | Extended error with optional 3rd token detail | ❌ | ❌ | ✅ | Preserved in `last_error_code` / `last_error_detail`; `@ERR,unknown` during probing enters Standard XDR mode immediately. |

#### 2.6.1 `@SIG` (`tap=i2s_mem`) vs `@IQ` (`tap=dsp_ring`): Boundaries, Coexistence & Selection

Both commands coexist in the Layer B `@` namespace with cleanly separated responsibilities:

| Dimension | `@SIG` (`tap=i2s_mem`) | `@IQ` (`tap=dsp_ring`) |
| :--- | :--- | :--- |
| **Role** | Audio / I2S baseband output routing (out-of-band continuous stream) | Control-plane in-band DSP memory direct read (snapshot / burst stream) |
| **Transport** | TEF I2S → STM32/bridge → USB UAC 48 kHz stereo (`L=I, R=Q`) | Existing XDR serial / TCP text channel (`@IQ,meta` / `data` / `END`) |
| **Continuity & Use Case** | Continuous ±24 kHz spectrum, waterfall, live software demod (USB/LSB/CW/AM/SAM), recording | Non-continuous 128-pair blocks with inter-block time gaps; audio-free spectrum snapshot / burst observation |
| **Tap Semantics & Compatibility** | Example: `@SIG,iq,mem,tap=i2s_mem,fmt=complex_iq,fs=48000,center=0,bw=40000,draft=1`. Older firmware omitting `tap=` on `@SIG,iq,mem` automatically falls back to `tap=i2s_mem`. Subsequent `@INFO` snapshots preserve `sig_tap` until exiting IQ mode (`@SIG,off` / `@MODE`). | `@IQ,meta` explicitly reports `tap=dsp_ring`. Requires non-WFM demod and `@SIG,off` (mutually exclusive with active `@SIG` I2S routing on the same tuner). |
| **When to Choose** | Hardware has an I2S / USB UAC audio path and you want continuous waterfall, live audio monitoring, or software demodulation. | Hardware has control-plane serial/TCP only (no UAC/I2S audio bridge) and you want quick baseband snapshots or burst waterfall inspection. |

### 2.7 Retired Layer C Commands

The 29 legacy bare two-letter management command constructors (`VI`, `AI`, `AD`, `AS`, `TI`, `TS`, `PI`, `PR`, `SI`, `SR`, `WI`, `WE`, `WM`, `WF`, `WC`, `BI`, `BE`, `OI`, `NI`, `NE`, `NP`, `NT`, `OE`, `OH`, `OP`, `OT`, `RI`, `RE`, `RP`), ghost single-letter commands (`E`, `L`, `N`, `O`, `V?`, `VQ`), and obsolete audio-path `@IQ` routing / `@DISC` / `@FILTER` / `@MODE,iq|disc` / `@STEP` / `@MUTE_TUNE` / `@SSB_AGC` / `@SAM_SIDE` / `@POLAR` / `@FMSI` / `@DECODER` / `@DEC` commands have been removed from `core/` with zero aliases (modern `@IQ,read|stream|stop` is exclusively for control-plane DSP Ring direct read, see §2.6.1). Log redaction for `NP,` and `WF,` remains active alongside `@SYS,tcp,pass,` / `@SYS,tcp,password,` / `@SYS,tcp,set,pass,` (and `pwd`/`psk`/`secret`/`sta` variants) and `@SYS,wifi,sta,` / `@SYS,wifi,set,sta,` as defense-in-depth for manual raw commands.

---

## 3. Dual-Mode Auto-Negotiation & `@CAP` Capability Discovery

### 3.1 Auto-Discovery Flow

1. On connect, `RadioController` sends standard Layer A `x` and waits for `OK`.
2. Right after `OK` (Owner only; skipped for Guest `a1`), `RadioController` sets `protocol_mode = Probing` and sends `@CAP` once with an RTT-aware timeout (`max(400 ms, min(2*RTT + 150 ms, 3000 ms))` on TCP; `400 ms` on serial/USB).
3. If `@CAP,proto=1,...` through `@CAP,END` arrives:
   - Transitions to **`Extended`** (`"Ready · TEF6686 (Ext)"`).
   - Dynamically enables features from `bands`, `demod`, `feat`, `paths` (`af|disc|if|iq`), `disc`, `iq_modes` (`zero_if|offset6|offset8|offset12`), `sig_bw` (open positive integer kHz list), and `iq_draft` (`0|1`).
   - Automatically sends one-shot `@INFO` to sync runtime state.
4. If the probe timeout elapses (`max(400 ms, min(2*RTT + 150 ms, 3000 ms))` on TCP; `400 ms` on serial/USB) with no `@CAP` reply, or the peer returns `@ERR,unknown`:
   - Transitions to **`Standard XDR`** (`"Ready · Standard XDR"`).
   - Tolerates double-newline `\n\n` on `S` frames (e.g. PE5PVB v3.0.0).
   - Falls back to `W` for bandwidth and `T` / `M0` / `M1` for tuning and band/mode selection.
   - Disables extended UI buttons with tooltip, clamps tuning safely to rated broadcast bands, and **never sends `@` commands** for the rest of the session.

---

## Related Documentation

- [docs/CAPABILITIES.md](CAPABILITIES.md) — Feature comparison across USB vs. XDR TCP and all 10 built-in digital decoders
- [docs/ARCHITECTURE.md](ARCHITECTURE.md) — `core/` / `app/` / `android/` layering & threading model
- [SECURITY.md](../SECURITY.md) — XDR TCP plaintext threat model, Tailscale/VPN/SSH guidance, credential storage & log redaction
