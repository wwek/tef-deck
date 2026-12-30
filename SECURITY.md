# Security Policy

**English** | [简体中文](SECURITY.zh.md)

## Security Architecture & Known Protocol Boundaries

### 1. XDR-GTK / `xdrd` TCP Transport Has No Built-In TLS
- The upstream XDR-GTK / `xdrd` TCP protocol runs over **plaintext TCP** with a **SHA-1 challenge-response (`salt + password`)** handshake. It does **not** encrypt control traffic, frequency telemetry, or RDS metadata on the wire.
- **Strong Recommendation**: Never expose port `7373` directly to the public Internet. For remote access outside a trusted LAN, always wrap XDR TCP inside an encrypted tunnel such as **Tailscale**, **WireGuard / VPN**, or **SSH local port forwarding** (`ssh -L 7373:127.0.0.1:7373 user@host`).

### 2. Local Credential Protection & Log Redaction
- **Android**: Saved XDR TCP server passwords are never stored in plaintext C++ JSON files. They are encrypted via **Android Keystore (`AES-256-GCM`)** (`CredentialVault.kt`), decrypted into memory only when opening a connection, and `android:allowBackup="false"` is enforced in `AndroidManifest.xml` so cloud/ADB backups do not extract vault preferences.
- **Desktop (macOS / Linux / Windows)**: `ServerProfileStore::save()` creates temporary files on POSIX with strict `0600` permissions (`open(..., O_CREAT | O_TRUNC, 0600)`), retries `EINTR`, flushes via `fsync()`, and atomically replaces the target via `rename()`. Safe profile export strips all passwords by default.
- **Log Redaction**: Passwords, SHA-1 challenge responses, and sensitive firmware management commands (`NP,<password>`, `WF,<ssid>,<password>`) are strictly redacted before entering protocol logs.

### 3. In-App Update Checks & Mirror Trust Boundary
- Update checks target only official HTTPS URLs under `https://api.github.com/repos/wwek/tef-deck/releases` and `https://github.com/wwek/tef-deck/releases` (strict prefix boundary; path traversal `..`, backslashes, `@`, `?`, `#`, and percent-encoded `%2e`/`%2f`/`%5c`/`%00` are rejected, and redirects are restricted to HTTPS).
- Users may optionally configure a custom **HTTPS mirror template** (`{url}` / `{urlenc}`) with `Auto`, `GitHub Only`, or `Mirror Only` source policies. Custom mirrors are user-supplied trust boundaries—only use mirrors you control or trust.
- On **Desktop**, clicking **Download Update** opens the validated official GitHub release URL in the system browser. On **Android**, in-app APK download requires a verified 64-hex SHA-256 checksum from `SHA256SUMS.txt` (with no silent downgrade if `SHA256SUMS.txt` fails to fetch) before launching the system package installer via `FileProvider`.
- Always verify manually downloaded archives against the published `SHA256SUMS.txt`.

### 4. Compliance Boundary (RX-Only)
- TEF Deck is strictly **receive-only (RX-Only)** with zero RF transmission or decryption capabilities, and ships with **no pre-configured third-party public server addresses or credentials**.

---

## Reporting a Vulnerability

Please **do not** report security vulnerabilities in public GitHub Issues.

Use **GitHub Security Advisories** for private, coordinated disclosure:
- [Open a private security advisory](https://github.com/wwek/tef-deck/security/advisories/new)

Include the affected platform/version, reproduction steps, and potential impact. We will acknowledge receipt and coordinate a fix before public disclosure.
