package cn.tefconsole.app

import android.content.Context
import android.content.Intent
import android.net.Uri
import android.os.Build
import android.provider.Settings
import android.util.Log
import androidx.core.content.FileProvider
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import java.io.BufferedReader
import java.io.File
import java.io.FileOutputStream
import java.io.InputStreamReader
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

    private fun httpGetText(url: String, userAgent: String, timeoutMs: Int = 5000): Pair<Int, String> {
        var conn: HttpURLConnection? = null
        return try {
            conn = (URL(url).openConnection() as HttpURLConnection).apply {
                requestMethod = "GET"
                instanceFollowRedirects = true
                connectTimeout = timeoutMs
                readTimeout = timeoutMs
                setRequestProperty("Accept", "application/vnd.github+json")
                setRequestProperty("User-Agent", userAgent)
            }
            val code = conn.responseCode
            if (code == HttpURLConnection.HTTP_OK) {
                val body = BufferedReader(InputStreamReader(conn.inputStream, Charsets.UTF_8))
                    .use { it.readText() }
                code to body
            } else {
                code to ""
            }
        } catch (t: Throwable) {
            Log.w(TAG, "HTTP GET failed for $url", t)
            -1 to ""
        } finally {
            conn?.disconnect()
        }
    }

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
                val (code, body) = httpGetText(url, ua, 5000)
                lastCode = code
                if (code == HttpURLConnection.HTTP_OK && body.isNotEmpty()) {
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
     * against SHA256SUMS.txt and/or the GitHub API asset digest before returning Ready.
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

        // 1. Fetch SHA256SUMS.txt if present and resolve mandatory expected SHA-256.
        var sumsText = ""
        if (release.sumsUrl.isNotEmpty()) {
            for (url in candidateUrls(release.sumsUrl)) {
                val (code, body) = httpGetText(url, ua, 6000)
                if (code == HttpURLConnection.HTTP_OK && body.isNotEmpty()) {
                    sumsText = body
                    break
                }
            }
        }
        val expected = UpdateLogic.expectedChecksum(sumsText, release.apkName, release.digest)
        if (expected == null) {
            return@withContext DownloadApkOutcome.Failed("SHA-256 mismatch between SHA256SUMS and API digest")
        }
        if (expected.isEmpty()) {
            return@withContext DownloadApkOutcome.Failed("Missing SHA-256 checksum; refusing unverified APK")
        }

        // 2. Download APK via official URL with optional mirror fallback.
        val dir = File(context.cacheDir, "updates").apply { mkdirs() }
        val safeName = release.apkName.replace(Regex("[^A-Za-z0-9._-]"), "_")
        val tmpFile = File(dir, "$safeName.part")
        val finalFile = File(dir, safeName)
        var downloaded = false

        for (url in candidateUrls(release.downloadUrl)) {
            var conn: HttpURLConnection? = null
            try {
                conn = (URL(url).openConnection() as HttpURLConnection).apply {
                    requestMethod = "GET"
                    instanceFollowRedirects = true
                    connectTimeout = 8000
                    readTimeout = 20000
                    setRequestProperty("User-Agent", ua)
                }
                if (conn.responseCode != HttpURLConnection.HTTP_OK) continue
                val total = conn.contentLengthLong.takeIf { it > 0L } ?: release.assetSize
                var readTotal = 0L
                conn.inputStream.use { input ->
                    FileOutputStream(tmpFile).use { output ->
                        val buf = ByteArray(16384)
                        while (true) {
                            val n = input.read(buf)
                            if (n <= 0) break
                            output.write(buf, 0, n)
                            readTotal += n
                            if (total > 0L) {
                                onProgress((readTotal.toFloat() / total.toFloat()).coerceIn(0f, 1f))
                            }
                        }
                    }
                }
                downloaded = true
                break
            } catch (t: Throwable) {
                Log.w(TAG, "APK download failed from $url", t)
                tmpFile.delete()
            } finally {
                conn?.disconnect()
            }
        }
        if (!downloaded || !tmpFile.exists()) {
            tmpFile.delete()
            return@withContext DownloadApkOutcome.Failed("Download failed")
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
    }
}
