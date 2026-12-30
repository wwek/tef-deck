# Frequently Asked Questions (FAQ)

**English** | [简体中文](FAQ.zh.md)

### 1. Why did XDR TCP stop reconnecting with "Authentication failed (a0)"?
When an `xdrd` or ESP32 `xdr_tcp` server rejects the SHA-1 challenge response, it replies `a0`. TEF Deck intentionally trips a circuit breaker instead of hammering the server in a reconnect loop. Edit your server password (or enable **Guest read-only** if the server allows guests) and reconnect.

### 2. What is Guest Read-Only mode (`a1`)?
Servers like `xdrd` grant read-only telemetry access (`a1`) when connecting without an owner password. TEF Deck automatically locks frequency tuning, band switching, settings, and band scans while continuing to display live frequency, dBf S-Meter, WAM/USN, and RDS updates. Idle guest sessions with zero authenticated owners (`o0,*`) are exempt from the 6-second stall reconnect timer.

### 3. Does XDR TCP carry audio?
No. The standard XDR-GTK TCP protocol carries control and telemetry only. For remote audio, pair XDR TCP with your server's own audio stream (e.g. WebSocket/RTP/Icecast) or use local USB UAC audio when connected directly via USB.

### 4. Can I run TEF Deck on an older Android 7.0 phone/tablet as a dedicated radio desk screen?
Yes! TEF Deck targets **Android 7.0+ (`minSdk = 24`)** through **Android 15 (`targetSdk = 35`)**. For USB OTG serial control, make sure your device supports Android USB Host mode and use a data-capable OTG cable/adapter.

### 5. Is my XDR TCP password safe?
Passwords are never written to logs, Android stores them in **Android Keystore (`AES-256-GCM`)** with `allowBackup=false`, and POSIX desktop stores profiles atomically with `0600` permissions. However, because the XDR TCP wire protocol itself has no TLS, always use **Tailscale / VPN / SSH tunneling** over untrusted networks (see [SECURITY.md](../SECURITY.md)).

### 6. Why are there no built-in public online SDR/FM servers?
By design, TEF Deck is a neutral RX-Only hardware console with zero hardcoded third-party public server directories. You configure only your own local hardware or authorized remote receivers.
