package cn.tefconsole.app

import android.content.Context
import android.content.Intent
import android.net.Uri
import android.os.Build
import android.provider.Settings
import android.util.Log
import androidx.core.content.FileProvider
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.withContext
import java.io.ByteArrayOutputStream
import java.io.File
import java.io.FileOutputStream
import java.net.HttpURLConnection
import java.net.URL

sealed class UpdateCheckOutcome {
    data class UpdateAvailable(val release: ReleaseInfo) : UpdateCheckOutcome()
    data class UpToDate(val currentVersion: String) : UpdateCheckOutcome()
    data class Error(val reason: ErrorReason) : UpdateCheckOutcome()
    object Suppressed : UpdateCheckOutcome()

    enum class ErrorReason {
        NO_RELEASE,
        RATE_LIMITED,
        NETWORK,
        BAD_MIRROR,
    }
}

sealed class DownloadApkOutcome {
    data class Ready(val apkFile: File, val sha256: String) : DownloadApkOutcome()
    data class Failed(val reason: String) : DownloadApkOutcome()
}

enum class InstallLaunchResult {
    LAUNCHED,
    NEED_UNKNOWN_SOURCES_PERMISSION,
    FAILED,
}

/**
 * Lightweight Android GitHub Releases update manager (API 24–35 compatible):
 * - Official URL whitelist + optional HTTPS mirror fallback ({url}/{urlenc})
 * - Mandatory SHA-256 verification (SHA256SUMS.txt + GitHub API digest cross-check)
 * - FileProvider APK installation with API 26+ unknown-sources permission guidance
 */
class UpdateManager(context: Context) {
    private val prefs = context.applicationContext.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)

    var autoCheckEnabled: Boolean
        get() = prefs.getBoolean(KEY_AUTO_CHECK, true)
        set(value) {
            prefs.edit().putBoolean(KEY_AUTO_CHECK, value).apply()
        }

    var lastCheckEpochSec: Long
        get() = prefs.getLong(KEY_LAST_CHECK, 0L)
        private set(value) {
            prefs.edit().putLong(KEY_LAST_CHECK, value).apply()
        }

    var skippedVersion: String
        get() = prefs.getString(KEY_SKIPPED_VERSION, "").orEmpty()
        set(value) {
            prefs.edit().putString(KEY_SKIPPED_VERSION, UpdateLogic.normalizeVersion(value)).apply()
        }

    var updateSource: Int
        get() = prefs.getInt(KEY_SOURCE, UpdateLogic.SOURCE_AUTO).coerceIn(0, 2)
        set(value) {
            prefs.edit().putInt(KEY_SOURCE, value.coerceIn(0, 2)).apply()
        }

    var mirrorTemplate: String
        get() = prefs.getString(KEY_MIRROR, "").orEmpty()
        set(value) {
            prefs.edit().putString(KEY_MIRROR, value.trim()).apply()
        }

    fun shouldRunAutoCheck(nowEpochSec: Long = System.currentTimeMillis() / 1000L): Boolean =
        UpdateLogic.shouldAutoCheck(autoCheckEnabled, lastCheckEpochSec, nowEpochSec)

    private fun candidateUrls(officialUrl: String): List<String> {
        if (!UpdateLogic.isOfficialUrl(officialUrl)) return emptyList()
        val mirror = UpdateLogic.mirrorUrl(mirrorTemplate, officialUrl)
        return when (updateSource) {
            UpdateLogic.SOURCE_GITHUB_ONLY -> listOf(officialUrl)
            UpdateLogic.SOURCE_MIRROR_ONLY -> if (mirror.isNotEmpty()) listOf(mirror) else emptyList()
            else -> if (mirror.isNotEmpty()) listOf(officialUrl, mirror) else listOf(officialUrl)
        }
    }

    private suspend fun httpGetText(
        url: String,
        userAgent: String,
        timeoutMs: Int = 5000,
        maxBytes: Int = MAX_TEXT_BYTES,
    ): Pair<Int, String> {
        var conn: HttpURLConnection? = null
        return try {
            val parsed = URL(url)
            if (!parsed.protocol.equals("https", ignoreCase = true)) {
                return -1 to ""
            }
            conn = (parsed.openConnection() as HttpURLConnection).apply {
                requestMethod = "GET"
                instanceFollowRedirects = true
                connectTimeout = timeoutMs
                readTimeout = timeoutMs
                setRequestProperty("Accept", "application/vnd.github+json")
                setRequestProperty("User-Agent", userAgent)
            }
            val code = conn.responseCode
            if (!conn.url.protocol.equals("https", ignoreCase = true)) {
                Log.w(TAG, "Refused non-HTTPS redirect for $url")
                return -1 to ""
            }
            if (code == HttpURLConnection.HTTP_OK) {
                val contentLen = conn.contentLengthLong
                if (contentLen > maxBytes.toLong()) {
                    Log.w(TAG, "Text response exceeded $maxBytes bytes for $url")
                    return -1 to ""
                }
                val baos = ByteArrayOutputStream()
                val buf = ByteArray(8192)
                var total = 0
                conn.inputStream.use { input ->
                    while (true) {
                        currentCoroutineContext().ensureActive()
                        val n = input.read(buf)
                        if (n <= 0) break
                        total += n
                        if (total > maxBytes) {
                            Log.w(TAG, "Text stream exceeded $maxBytes bytes for $url")
                            return -1 to ""
                        }
                        baos.write(buf, 0, n)
                    }
                }
                code to baos.toString(Charsets.UTF_8.name())
            } else {
                code to ""
            }
        } catch (ce: CancellationException) {
            throw ce
        } catch (t: Throwable) {
            Log.w(TAG, "HTTP GET failed for $url", t)
            -1 to ""
        } finally {
            conn?.disconnect()
        }
    }

    @Volatile
    private var lastMetadataFromOfficialGitHub: Boolean = false

    suspend fun checkForUpdates(currentVersion: String, manual: Boolean): UpdateCheckOutcome =
        withContext(Dispatchers.IO) {
            lastCheckEpochSec = System.currentTimeMillis() / 1000L
            val candidates = candidateUrls(UpdateLogic.API_LATEST_URL)
            if (candidates.isEmpty()) {
                return@withContext UpdateCheckOutcome.Error(UpdateCheckOutcome.ErrorReason.BAD_MIRROR)
            }
            val ua = "TEFDeck/$currentVersion"
            var lastCode = -1
            for (url in candidates) {
                currentCoroutineContext().ensureActive()
                val (code, body) = httpGetText(url, ua, 5000, MAX_TEXT_BYTES)
                lastCode = code
                if (code == HttpURLConnection.HTTP_OK && body.isNotEmpty()) {
                    lastMetadataFromOfficialGitHub = (url == UpdateLogic.API_LATEST_URL)
                    val release = UpdateLogic.parseLatestReleaseJson(body)
                        ?: return@withContext UpdateCheckOutcome.Error(UpdateCheckOutcome.ErrorReason.NO_RELEASE)
                    return@withContext when {
                        UpdateLogic.compareVersions(release.version, currentVersion) <= 0 ->
                            UpdateCheckOutcome.UpToDate(currentVersion)
                        UpdateLogic.shouldNotifyUpdate(currentVersion, release, skippedVersion, manual) ->
                            UpdateCheckOutcome.UpdateAvailable(release)
                        else -> UpdateCheckOutcome.Suppressed
                    }
                }
            }
            when (lastCode) {
                HttpURLConnection.HTTP_NOT_FOUND ->
                    UpdateCheckOutcome.Error(UpdateCheckOutcome.ErrorReason.NO_RELEASE)
                HttpURLConnection.HTTP_FORBIDDEN ->
                    UpdateCheckOutcome.Error(UpdateCheckOutcome.ErrorReason.RATE_LIMITED)
                else ->
                    UpdateCheckOutcome.Error(UpdateCheckOutcome.ErrorReason.NETWORK)
            }
        }

    /**
     * Downloads the release APK into cacheDir/updates/ and strictly verifies SHA-256
     * against SHA256SUMS.txt (no silent fallback when SHA256SUMS.txt fails to fetch)
     * before returning Ready.
     */
    suspend fun downloadAndVerifyApk(
        context: Context,
        release: ReleaseInfo,
        currentVersion: String,
        onProgress: (Float) -> Unit = {},
    ): DownloadApkOutcome = withContext(Dispatchers.IO) {
        if (release.apkName.isEmpty() || !UpdateLogic.isOfficialUrl(release.downloadUrl)) {
            return@withContext DownloadApkOutcome.Failed("No verified APK asset available")
        }
        val ua = "TEFDeck/$currentVersion"

        // 1. Resolve mandatory 64-hex SHA-256 without silent downgrade when SHA256SUMS.txt fails.
        var sumsText = ""
        if (release.sumsUrl.isNotEmpty()) {
            for (url in candidateUrls(release.sumsUrl)) {
                currentCoroutineContext().ensureActive()
                val (code, body) = httpGetText(url, ua, 6000, MAX_TEXT_BYTES)
                if (code == HttpURLConnection.HTTP_OK && body.isNotEmpty()) {
                    sumsText = body
                    break
                }
            }
            if (sumsText.isEmpty() || UpdateLogic.checksumFor(sumsText, release.apkName).isEmpty()) {
                return@withContext DownloadApkOutcome.Failed(
                    "Unable to fetch SHA256SUMS.txt for ${release.apkName}; please download and verify manually on GitHub Releases."
                )
            }
        } else if (!lastMetadataFromOfficialGitHub) {
            return@withContext DownloadApkOutcome.Failed(
                "Release metadata came from a mirror without SHA256SUMS.txt; please download and verify manually on GitHub Releases."
            )
        }

        val expected = UpdateLogic.expectedChecksum(sumsText, release.apkName, release.digest)
        if (expected == null) {
            return@withContext DownloadApkOutcome.Failed("SHA-256 mismatch between SHA256SUMS and API digest; refusing install.")
        }
        if (expected.isEmpty()) {
            return@withContext DownloadApkOutcome.Failed(
                "Missing SHA-256 checksum; refusing unverified APK. Please verify and download manually on GitHub Releases."
            )
        }

        // 2. Clean stale update caches and download APK via official URL with optional mirror fallback.
        val dir = File(context.cacheDir, "updates").apply { mkdirs() }
        dir.listFiles()?.forEach { stale ->
            if (stale.isFile) stale.delete()
        }
        val safeName = release.apkName.replace(Regex("[^A-Za-z0-9._-]"), "_")
        val tmpFile = File(dir, "$safeName.part")
        val finalFile = File(dir, safeName)
        var downloaded = false
        var lastFailReason = "Download failed"

        for (url in candidateUrls(release.downloadUrl)) {
            currentCoroutineContext().ensureActive()
            var conn: HttpURLConnection? = null
            try {
                val parsed = URL(url)
                if (!parsed.protocol.equals("https", ignoreCase = true)) continue
                conn = (parsed.openConnection() as HttpURLConnection).apply {
                    requestMethod = "GET"
                    instanceFollowRedirects = true
                    connectTimeout = 8000
                    readTimeout = 20000
                    setRequestProperty("User-Agent", ua)
                }
                if (conn.responseCode != HttpURLConnection.HTTP_OK) continue
                if (!conn.url.protocol.equals("https", ignoreCase = true)) {
                    lastFailReason = "Refused insecure redirect while downloading APK"
                    continue
                }
                val contentLen = conn.contentLengthLong
                if (contentLen > MAX_APK_BYTES) {
                    lastFailReason = "APK exceeds maximum allowed size (${MAX_APK_BYTES / (1024 * 1024)} MiB)"
                    continue
                }
                val total = contentLen.takeIf { it > 0L } ?: release.assetSize
                var readTotal = 0L
                var lastReportedProgress = -1f
                var lastReportedMs = 0L
                conn.inputStream.use { input ->
                    FileOutputStream(tmpFile).use { output ->
                        val buf = ByteArray(16384)
                        while (true) {
                            currentCoroutineContext().ensureActive()
                            val n = input.read(buf)
                            if (n <= 0) break
                            readTotal += n
                            if (readTotal > MAX_APK_BYTES) {
                                throw IllegalStateException("APK exceeded ${MAX_APK_BYTES / (1024 * 1024)} MiB limit")
                            }
                            output.write(buf, 0, n)
                            if (total > 0L) {
                                val progress = (readTotal.toFloat() / total.toFloat()).coerceIn(0f, 1f)
                                val nowMs = System.currentTimeMillis()
                                if (progress - lastReportedProgress >= 0.01f || nowMs - lastReportedMs >= 100L || progress >= 1f) {
                                    lastReportedProgress = progress
                                    lastReportedMs = nowMs
                                    withContext(Dispatchers.Main) {
                                        onProgress(progress)
                                    }
                                }
                            }
                        }
                    }
                }
                downloaded = true
                break
            } catch (ce: CancellationException) {
                tmpFile.delete()
                throw ce
            } catch (t: Throwable) {
                Log.w(TAG, "APK download failed from $url", t)
                lastFailReason = t.message ?: "Download failed"
                tmpFile.delete()
            } finally {
                conn?.disconnect()
            }
        }
        if (!downloaded || !tmpFile.exists()) {
            tmpFile.delete()
            return@withContext DownloadApkOutcome.Failed(lastFailReason)
        }

        // 3. Verify SHA-256 of downloaded APK before exposing it to installer.
        val actual = try {
            UpdateLogic.sha256Hex(tmpFile)
        } catch (t: Throwable) {
            tmpFile.delete()
            return@withContext DownloadApkOutcome.Failed("Failed to hash downloaded APK")
        }
        if (!actual.equals(expected, ignoreCase = true)) {
            tmpFile.delete()
            return@withContext DownloadApkOutcome.Failed("SHA-256 checksum verification failed")
        }
        if (finalFile.exists()) finalFile.delete()
        if (!tmpFile.renameTo(finalFile)) {
            tmpFile.delete()
            return@withContext DownloadApkOutcome.Failed("Failed to finalize APK file")
        }
        DownloadApkOutcome.Ready(finalFile, actual)
    }

    /**
     * Launches the Android package installer for a SHA-256 verified APK via FileProvider.
     * Compatible with Android 7.0+ (API 24) through Android 15 (API 35).
     */
    fun launchApkInstaller(context: Context, apkFile: File): InstallLaunchResult {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O &&
            !context.packageManager.canRequestPackageInstalls()
        ) {
            try {
                val settingsIntent = Intent(
                    Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES,
                    Uri.parse("package:${context.packageName}"),
                ).apply {
                    addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
                }
                context.startActivity(settingsIntent)
            } catch (t: Throwable) {
                Log.w(TAG, "Could not open unknown sources settings", t)
            }
            return InstallLaunchResult.NEED_UNKNOWN_SOURCES_PERMISSION
        }
        return try {
            val uri = FileProvider.getUriForFile(
                context,
                "${context.packageName}.fileprovider",
                apkFile,
            )
            val intent = Intent(Intent.ACTION_VIEW).apply {
                setDataAndType(uri, "application/vnd.android.package-archive")
                addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
                addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
            }
            context.startActivity(intent)
            InstallLaunchResult.LAUNCHED
        } catch (t: Throwable) {
            Log.w(TAG, "Failed to launch APK installer", t)
            InstallLaunchResult.FAILED
        }
    }

    fun openReleaseDownload(context: Context, release: ReleaseInfo): Boolean {
        val target = if (UpdateLogic.isOfficialUrl(release.htmlUrl)) {
            release.htmlUrl
        } else {
            UpdateLogic.RELEASES_PAGE_URL
        }
        return try {
            val intent = Intent(Intent.ACTION_VIEW, Uri.parse(target)).apply {
                addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
            }
            context.startActivity(intent)
            true
        } catch (t: Throwable) {
            Log.w(TAG, "Failed to open release URL", t)
            false
        }
    }

    companion object {
        private const val TAG = "TefUpdateManager"
        private const val PREFS_NAME = "tef_update_prefs"
        private const val KEY_AUTO_CHECK = "auto_check_updates"
        private const val KEY_LAST_CHECK = "last_check_epoch"
        private const val KEY_SKIPPED_VERSION = "skipped_version"
        private const val KEY_SOURCE = "update_source"
        private const val KEY_MIRROR = "update_mirror"
        private const val MAX_TEXT_BYTES = 2 * 1024 * 1024
        private const val MAX_APK_BYTES = 150L * 1024L * 1024L
    }
}
