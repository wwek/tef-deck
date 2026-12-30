package cn.tefconsole.app

import java.io.File
import java.io.FileInputStream
import java.net.URI
import java.security.MessageDigest
import java.util.Locale

data class ReleaseInfo(
    val tag: String,
    val version: String,
    val notes: String,
    val htmlUrl: String,
    val apkName: String,
    val downloadUrl: String,
    val assetSize: Long,
    val prerelease: Boolean,
    val digest: String = "",
    val sumsUrl: String = "",
)

/**
 * Pure JVM update logic (zero Android framework imports) aligned with wwek/OnAir:
 * strict official GitHub URL whitelist, optional HTTPS mirror templates ({url}/{urlenc}),
 * SHA256SUMS.txt & API digest verification, semantic version comparison, and 24h throttling.
 */
object UpdateLogic {
    const val REPO_OWNER = "wwek"
    const val REPO_NAME = "tef-deck"
    const val API_LATEST_URL = "https://api.github.com/repos/$REPO_OWNER/$REPO_NAME/releases/latest"
    const val RELEASES_PAGE_URL = "https://github.com/$REPO_OWNER/$REPO_NAME/releases"
    const val AUTO_CHECK_INTERVAL_SEC = 24L * 60L * 60L

    // Update source policy: 0 = Auto (GitHub -> Mirror fallback), 1 = GitHub only, 2 = Mirror only.
    const val SOURCE_AUTO = 0
    const val SOURCE_GITHUB_ONLY = 1
    const val SOURCE_MIRROR_ONLY = 2

    private const val OFFICIAL_REL_PREFIX = "https://github.com/$REPO_OWNER/$REPO_NAME/releases"
    private const val OFFICIAL_API_PREFIX = "https://api.github.com/repos/$REPO_OWNER/$REPO_NAME/releases"

    private data class ParsedSemVer(
        val major: Int = 0,
        val minor: Int = 0,
        val patch: Int = 0,
        val isPrerelease: Boolean = false,
        val preKind: String = "",
        val preNum: Int = 0,
        val valid: Boolean = false,
    )

    fun normalizeVersion(raw: String): String {
        val trimmed = raw.trim()
        return if (trimmed.startsWith("v") || trimmed.startsWith("V")) {
            trimmed.substring(1)
        } else {
            trimmed
        }
    }

    private fun parseNonNegInt(s: String): Int? {
        if (s.isEmpty() || s.length > 9 || !s.all { it in '0'..'9' }) return null
        return s.toIntOrNull()
    }

    private fun isHex64(s: String): Boolean =
        s.length == 64 && s.all { it in '0'..'9' || it in 'a'..'f' || it in 'A'..'F' }

    private fun parseApiDigest(raw: String): String {
        val s = raw.trim()
        if (s.length == 71 && s.substring(0, 7).equals("sha256:", ignoreCase = true)) {
            val hex = s.substring(7).lowercase(Locale.US)
            if (isHex64(hex)) return hex
        }
        return ""
    }

    private fun prereleaseRank(kind: String): Int = when (kind) {
        "alpha", "a" -> 1
        "beta", "b" -> 2
        "rc" -> 3
        "" -> 0
        else -> 1
    }

    private fun parseSemVer(raw: String): ParsedSemVer {
        var s = normalizeVersion(raw)
        if (s.isEmpty()) return ParsedSemVer()
        val plus = s.indexOf('+')
        if (plus >= 0) s = s.substring(0, plus)

        val dash = s.indexOf('-')
        val core = if (dash >= 0) s.substring(0, dash) else s
        val pre = if (dash >= 0) s.substring(dash + 1).lowercase(Locale.US) else ""

        val parts = core.split('.')
        if (parts.size < 2 || parts.size > 3) return ParsedSemVer()
        val major = parseNonNegInt(parts[0]) ?: return ParsedSemVer()
        val minor = parseNonNegInt(parts[1]) ?: return ParsedSemVer()
        val patch = if (parts.size == 3) (parseNonNegInt(parts[2]) ?: return ParsedSemVer()) else 0

        if (pre.isEmpty() || pre == "debug") {
            return ParsedSemVer(major, minor, patch, isPrerelease = false, valid = true)
        }

        val dot = pre.indexOf('.')
        val preKind: String
        val preNum: Int
        if (dot >= 0) {
            preKind = pre.substring(0, dot)
            preNum = parseNonNegInt(pre.substring(dot + 1)) ?: 0
        } else {
            var split = pre.length
            while (split > 0 && pre[split - 1] in '0'..'9') split--
            preKind = pre.substring(0, split)
            preNum = if (split < pre.length) (parseNonNegInt(pre.substring(split)) ?: 0) else 0
        }
        return ParsedSemVer(major, minor, patch, true, preKind, preNum, true)
    }

    fun isValidVersion(raw: String): Boolean = parseSemVer(raw).valid

    fun compareVersions(a: String, b: String): Int {
        val va = parseSemVer(a)
        val vb = parseSemVer(b)
        if (!va.valid && !vb.valid) return 0
        if (!va.valid) return -1
        if (!vb.valid) return 1

        if (va.major != vb.major) return va.major.compareTo(vb.major)
        if (va.minor != vb.minor) return va.minor.compareTo(vb.minor)
        if (va.patch != vb.patch) return va.patch.compareTo(vb.patch)

        if (va.isPrerelease != vb.isPrerelease) return if (va.isPrerelease) -1 else 1
        if (!va.isPrerelease) return 0

        val ra = prereleaseRank(va.preKind)
        val rb = prereleaseRank(vb.preKind)
        if (ra != rb) return ra.compareTo(rb)
        if (va.preKind != vb.preKind) return va.preKind.compareTo(vb.preKind)
        return va.preNum.compareTo(vb.preNum)
    }

    /** Only trust official HTTPS GitHub API and GitHub Releases URLs for wwek/tef-deck. */
    fun isOfficialUrl(url: String): Boolean {
        val matchRel = url.startsWith(OFFICIAL_REL_PREFIX) &&
            (url.length == OFFICIAL_REL_PREFIX.length || url[OFFICIAL_REL_PREFIX.length] == '/')
        val matchApi = url.startsWith(OFFICIAL_API_PREFIX) &&
            (url.length == OFFICIAL_API_PREFIX.length || url[OFFICIAL_API_PREFIX.length] == '/')
        if (!matchRel && !matchApi) return false
        if (url.any { ch ->
                ch.code <= 0x20 || ch.code >= 0x7F || ch == '"' || ch == '\'' ||
                    ch == '`' || ch == '<' || ch == '>' || ch == ';' ||
                    ch == '\\' || ch == '?' || ch == '#' || ch == '@'
            }
        ) {
            return false
        }
        if (url.contains("..")) return false
        val lower = url.lowercase(Locale.US)
        if (lower.contains("%2e") || lower.contains("%2f") ||
            lower.contains("%5c") || lower.contains("%00")
        ) {
            return false
        }
        val uri = try {
            URI(url)
        } catch (_: Throwable) {
            return false
        }
        if (uri.scheme != "https" || uri.userInfo != null ||
            uri.rawQuery != null || uri.rawFragment != null
        ) {
            return false
        }
        val host = uri.host ?: return false
        if (host != "github.com" && host != "api.github.com") return false
        val rawPath = uri.rawPath ?: return false
        if (rawPath.split('/').any { it == "." || it == ".." }) return false
        return true
    }

    fun mirrorEnabled(source: Int, template: String): Boolean =
        template.trim().isNotEmpty() && (source == SOURCE_MIRROR_ONLY || source == SOURCE_AUTO)

    private fun percentEncode(s: String): String {
        val sb = StringBuilder(s.length + 16)
        val hex = "0123456789ABCDEF"
        for (b in s.toByteArray(Charsets.UTF_8)) {
            val c = b.toInt() and 0xFF
            val ok = (c in 'a'.code..'z'.code) || (c in 'A'.code..'Z'.code) ||
                (c in '0'.code..'9'.code) || c == '-'.code || c == '_'.code ||
                c == '.'.code || c == '~'.code
            if (ok) sb.append(c.toChar())
            else sb.append('%').append(hex[c shr 4]).append(hex[c and 0x0F])
        }
        return sb.toString()
    }

    /**
     * Build a mirror URL for an official GitHub URL using a user-configured HTTPS template.
     * Supports single-pass {url} / {urlenc} substitution or base-URL appending.
     */
    fun mirrorUrl(template: String, url: String): String {
        val tpl = template.trim()
        if (tpl.length < 12 || tpl.length > 400 || url.isEmpty() || url.length > 600) return ""
        if (!tpl.startsWith("https://")) return ""
        if (tpl.any {
                it.code <= 0x20 || it.code >= 0x7F || it == '"' || it == '\'' ||
                    it == '`' || it == '<' || it == '>' || it == ';' || it == '\\'
            }
        ) {
            return ""
        }
        val authEnd = tpl.indexOfAny(charArrayOf('/', '?', '#'), startIndex = 8)
            .let { if (it < 0) tpl.length else it }
        val authority = tpl.substring(8, authEnd)
        if (authority.isEmpty() || authority.contains('@') ||
            authority.contains('{') || authority.contains('}') ||
            authority.startsWith('.') || authority.endsWith('.') || authority.startsWith('-')
        ) {
            return ""
        }
        if (!authority.all { ch ->
                ch in 'a'..'z' || ch in 'A'..'Z' || ch in '0'..'9' ||
                    ch == '.' || ch == '-' || ch == ':' || ch == '[' || ch == ']'
            }
        ) {
            return ""
        }
        if (!authority.contains('.') && authority != "localhost") return ""
        if (!isOfficialUrl(url)) return ""
        val out = if (tpl.contains("{url}") || tpl.contains("{urlenc}")) {
            val sb = StringBuilder(tpl.length + url.length + 16)
            var placeholders = 0
            var i = 0
            while (i < tpl.length) {
                when {
                    tpl.startsWith("{url}", i) -> {
                        if (++placeholders > 2) return ""
                        sb.append(url)
                        i += 5
                    }
                    tpl.startsWith("{urlenc}", i) -> {
                        if (++placeholders > 2) return ""
                        sb.append(percentEncode(url))
                        i += 8
                    }
                    else -> { sb.append(tpl[i]); i++ }
                }
            }
            sb.toString()
        } else {
            tpl + (if (tpl.endsWith("/")) "" else "/") + url
        }
        return if (out.startsWith("https://")) out else ""
    }

    /** Parse "<64hex>  filename" or "<64hex> *filename" from SHA256SUMS.txt. */
    fun checksumFor(sumsText: String, assetName: String): String {
        if (sumsText.isEmpty() || assetName.isEmpty()) return ""
        for (rawLine in sumsText.lineSequence()) {
            val line = rawLine.trimEnd('\r')
            if (line.length < 66) continue
            val hash = line.substring(0, 64)
            if (!isHex64(hash)) continue
            if (line[64] != ' ' && line[64] != '\t') continue
            var idx = 65
            while (idx < line.length && (line[idx] == ' ' || line[idx] == '\t')) idx++
            if (idx < line.length && line[idx] == '*') idx++
            val name = line.substring(idx)
            if (name == assetName) return hash.lowercase(Locale.US)
        }
        return ""
    }

    /**
     * Cross-check SHA256SUMS.txt entry against GitHub API digest.
     * Returns null when both exist and disagree; returns "" when neither exists.
     */
    fun expectedChecksum(sumsText: String, assetName: String, apiDigest: String): String? {
        val fromSums = checksumFor(sumsText, assetName)
        val rawApi = apiDigest.trim().lowercase(Locale.US).removePrefix("sha256:")
        val fromApi = if (isHex64(rawApi)) rawApi else ""
        if (fromSums.isNotEmpty() && fromApi.isNotEmpty() && fromSums != fromApi) return null
        return fromSums.ifEmpty { fromApi }
    }

    fun sha256Hex(bytes: ByteArray): String {
        val md = MessageDigest.getInstance("SHA-256")
        val digest = md.digest(bytes)
        val sb = StringBuilder(64)
        for (b in digest) sb.append(String.format(Locale.US, "%02x", b.toInt() and 0xFF))
        return sb.toString()
    }

    fun sha256Hex(file: File): String {
        val md = MessageDigest.getInstance("SHA-256")
        val buf = ByteArray(16384)
        FileInputStream(file).use { input ->
            while (true) {
                val n = input.read(buf)
                if (n <= 0) break
                md.update(buf, 0, n)
            }
        }
        val digest = md.digest()
        val sb = StringBuilder(64)
        for (b in digest) sb.append(String.format(Locale.US, "%02x", b.toInt() and 0xFF))
        return sb.toString()
    }

    /** Minimal strict RFC 8259 JSON parser (depth-capped, zero Android dependencies). */
    internal fun parseJson(text: String): Any? {
        var idx = 0
        val n = text.length
        fun skipWs() {
            while (idx < n && (text[idx] == ' ' || text[idx] == '\t' || text[idx] == '\r' || text[idx] == '\n')) {
                idx++
            }
        }
        fun parseString(): String? {
            if (idx >= n || text[idx] != '"') return null
            idx++
            val sb = StringBuilder()
            while (idx < n) {
                val c = text[idx++]
                when {
                    c == '"' -> return sb.toString()
                    c.code < 0x20 -> return null
                    c == '\\' -> {
                        if (idx >= n) return null
                        when (val esc = text[idx++]) {
                            '"', '\\', '/' -> sb.append(esc)
                            'b' -> sb.append('\b')
                            'f' -> sb.append('\u000C')
                            'n' -> sb.append('\n')
                            'r' -> sb.append('\r')
                            't' -> sb.append('\t')
                            'u' -> {
                                if (idx + 4 > n) return null
                                val code = text.substring(idx, idx + 4).toIntOrNull(16) ?: return null
                                idx += 4
                                sb.append(code.toChar())
                            }
                            else -> return null
                        }
                    }
                    else -> sb.append(c)
                }
            }
            return null
        }
        fun parseValue(depth: Int): Any? {
            if (depth > 32) return null
            skipWs()
            if (idx >= n) return null
            return when (text[idx]) {
                '"' -> parseString()
                '{' -> {
                    idx++
                    val map = LinkedHashMap<String, Any?>()
                    skipWs()
                    if (idx < n && text[idx] == '}') {
                        idx++
                        return map
                    }
                    while (true) {
                        skipWs()
                        val key = parseString() ?: return null
                        skipWs()
                        if (idx >= n || text[idx] != ':') return null
                        idx++
                        val v = parseValue(depth + 1)
                        if (v == null && !text.substring(0, idx).trimEnd().endsWith("null")) return null
                        map[key] = v
                        skipWs()
                        if (idx >= n) return null
                        when (text[idx]) {
                            ',' -> idx++
                            '}' -> {
                                idx++
                                return map
                            }
                            else -> return null
                        }
                    }
                }
                '[' -> {
                    idx++
                    val list = ArrayList<Any?>()
                    skipWs()
                    if (idx < n && text[idx] == ']') {
                        idx++
                        return list
                    }
                    while (true) {
                        val v = parseValue(depth + 1)
                        if (v == null && !text.substring(0, idx).trimEnd().endsWith("null")) return null
                        list.add(v)
                        skipWs()
                        if (idx >= n) return null
                        when (text[idx]) {
                            ',' -> idx++
                            ']' -> {
                                idx++
                                return list
                            }
                            else -> return null
                        }
                    }
                }
                't' -> if (text.startsWith("true", idx)) { idx += 4; true } else null
                'f' -> if (text.startsWith("false", idx)) { idx += 5; false } else null
                'n' -> if (text.startsWith("null", idx)) { idx += 4; null } else null
                else -> {
                    val start = idx
                    if (text[idx] == '-') idx++
                    val digitsStart = idx
                    while (idx < n && text[idx] in '0'..'9') idx++
                    if (idx == digitsStart) return null
                    if (idx < n && text[idx] == '.') {
                        idx++
                        val fracStart = idx
                        while (idx < n && text[idx] in '0'..'9') idx++
                        if (idx == fracStart) return null
                    }
                    if (idx < n && (text[idx] == 'e' || text[idx] == 'E')) {
                        idx++
                        if (idx < n && (text[idx] == '+' || text[idx] == '-')) idx++
                        val expStart = idx
                        while (idx < n && text[idx] in '0'..'9') idx++
                        if (idx == expStart) return null
                    }
                    text.substring(start, idx).toDoubleOrNull()
                }
            }
        }
        val result = parseValue(0) ?: return null
        skipWs()
        return if (idx == n) result else null
    }

    fun parseLatestReleaseJson(rawJson: String): ReleaseInfo? {
        if (rawJson.isBlank()) return null
        val root = parseJson(rawJson) as? Map<*, *> ?: return null
        if (root["draft"] == true) return null

        val tag = (root["tag_name"] as? String)?.trim().orEmpty()
        val parsed = parseSemVer(tag)
        if (!parsed.valid) return null

        val htmlRaw = (root["html_url"] as? String)?.trim().orEmpty()
        val htmlUrl = if (isOfficialUrl(htmlRaw)) htmlRaw else RELEASES_PAGE_URL
        val notes = (root["body"] as? String)?.trim().orEmpty()
        val prerelease = (root["prerelease"] == true) || parsed.isPrerelease

        var bestScore = -1
        var bestName = ""
        var bestUrl = htmlUrl
        var bestSize = 0L
        var bestDigest = ""
        var sumsUrl = ""

        val assets = root["assets"] as? List<*>
        if (assets != null) {
            for (item in assets) {
                val obj = item as? Map<*, *> ?: continue
                val name = (obj["name"] as? String)?.trim().orEmpty()
                val url = (obj["browser_download_url"] as? String)?.trim().orEmpty()
                if (name.isEmpty() || !isOfficialUrl(url)) continue
                val lower = name.lowercase(Locale.US)
                if (lower == "sha256sums.txt") {
                    sumsUrl = url
                    continue
                }
                if (!lower.endsWith(".apk")) continue
                var score = 20
                if (lower.contains("unsigned")) score -= 10
                if (lower.contains("arm64")) score += 5
                if (score > bestScore) {
                    bestScore = score
                    bestName = name
                    bestUrl = url
                    bestSize = (obj["size"] as? Number)?.toLong() ?: 0L
                    bestDigest = parseApiDigest((obj["digest"] as? String).orEmpty())
                }
            }
        }

        return ReleaseInfo(
            tag = tag,
            version = normalizeVersion(tag),
            notes = notes,
            htmlUrl = htmlUrl,
            apkName = bestName,
            downloadUrl = bestUrl,
            assetSize = bestSize,
            prerelease = prerelease,
            digest = bestDigest,
            sumsUrl = sumsUrl,
        )
    }

    fun shouldAutoCheck(autoEnabled: Boolean, lastCheckEpochSec: Long, nowEpochSec: Long): Boolean {
        if (!autoEnabled) return false
        if (lastCheckEpochSec <= 0L) return true
        if (nowEpochSec < lastCheckEpochSec) return true
        return (nowEpochSec - lastCheckEpochSec) >= AUTO_CHECK_INTERVAL_SEC
    }

    fun shouldNotifyUpdate(
        currentVersion: String,
        release: ReleaseInfo,
        skippedVersion: String,
        manual: Boolean,
    ): Boolean {
        if (compareVersions(release.version, currentVersion) <= 0) return false
        if (!manual && skippedVersion.isNotBlank() &&
            compareVersions(release.version, skippedVersion) == 0
        ) {
            return false
        }
        return true
    }
}
