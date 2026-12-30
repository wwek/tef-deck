package cn.tefconsole.app

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

class UpdateLogicTest {
    @Test
    fun semanticVersionComparisonHandlesStablePrereleaseAndInvalid() {
        assertTrue(UpdateLogic.compareVersions("v0.2.0", "0.1.9") > 0)
        assertTrue(UpdateLogic.compareVersions("0.1.9", "v0.2.0") < 0)
        assertEquals(0, UpdateLogic.compareVersions("v0.2.0", "0.2.0"))
        assertTrue(UpdateLogic.compareVersions("0.2.0", "0.2.0-beta.2") > 0)
        assertTrue(UpdateLogic.compareVersions("0.2.0-beta.2", "0.2.0-beta.1") > 0)
        assertTrue(UpdateLogic.compareVersions("0.2.0-beta.10", "0.2.0-beta.2") > 0)
        assertTrue(UpdateLogic.compareVersions("0.2.0-rc.1", "0.2.0-beta.9") > 0)
        assertTrue(UpdateLogic.compareVersions("0.2.0-beta.1", "0.2.0-alpha.5") > 0)
        assertEquals(0, UpdateLogic.compareVersions("0.2.0", "0.2.0-debug"))
        assertTrue(UpdateLogic.compareVersions("0.1.0", "garbage") > 0)
        assertEquals(0, UpdateLogic.compareVersions("garbage", ""))
        assertFalse(UpdateLogic.isValidVersion("1.2.3.4"))
    }

    @Test
    fun officialUrlWhitelistAcceptsApiAndReleasesOnly() {
        assertTrue(UpdateLogic.isOfficialUrl(UpdateLogic.API_LATEST_URL))
        assertTrue(UpdateLogic.isOfficialUrl("https://api.github.com/repos/wwek/tef-deck/releases"))
        assertTrue(UpdateLogic.isOfficialUrl("https://github.com/wwek/tef-deck/releases"))
        assertTrue(UpdateLogic.isOfficialUrl("https://github.com/wwek/tef-deck/releases/tag/v0.2.0"))
        assertTrue(UpdateLogic.isOfficialUrl("https://github.com/wwek/tef-deck/releases/download/v0.2.0/tef-deck-0.2.0-android-arm64-v8a.apk"))
        // Strict /releases boundary (must reject /readme, /releases2, spoofed repo).
        assertFalse(UpdateLogic.isOfficialUrl("https://api.github.com/repos/wwek/tef-deck/readme"))
        assertFalse(UpdateLogic.isOfficialUrl("https://api.github.com/repos/wwek/tef-deck/releases2"))
        assertFalse(UpdateLogic.isOfficialUrl("https://github.com/wwek/tef-deck.evil.com/releases/tag/v0.2.0"))
        // Path traversal, backslashes, encoded traversal, @, ?, # must all be rejected.
        assertFalse(UpdateLogic.isOfficialUrl("https://github.com/wwek/tef-deck/releases/../../../attacker/evil/releases/download/v1/malware.apk"))
        assertFalse(UpdateLogic.isOfficialUrl("https://github.com/wwek/tef-deck/releases/%2e%2e/evil"))
        assertFalse(UpdateLogic.isOfficialUrl("https://github.com/wwek/tef-deck/releases/%2E%2E/%2Fevil"))
        assertFalse(UpdateLogic.isOfficialUrl("https://github.com/wwek/tef-deck/releases/tag\\v0.2.0"))
        assertFalse(UpdateLogic.isOfficialUrl("https://github.com/wwek/tef-deck/releases/%5cevil"))
        assertFalse(UpdateLogic.isOfficialUrl("https://github.com/wwek/tef-deck/releases/tag/v1@evil.com"))
        assertFalse(UpdateLogic.isOfficialUrl("https://github.com/wwek/tef-deck/releases/tag/v1?x=1"))
        assertFalse(UpdateLogic.isOfficialUrl("https://github.com/wwek/tef-deck/releases/tag/v1#frag"))
        assertFalse(UpdateLogic.isOfficialUrl("http://github.com/wwek/tef-deck/releases/tag/v0.2.0"))
        assertFalse(UpdateLogic.isOfficialUrl("https://evil.example/wwek/tef-deck/releases/v0.2.0"))
        assertFalse(UpdateLogic.isOfficialUrl("https://github.com/wwek/tef-deck/releases/tag/v1 \"bad"))
        assertFalse(UpdateLogic.isOfficialUrl("https://github.com/wwek/tef-deck/releases/tag/v1;rm"))
    }

    @Test
    fun mirrorUrlSupportsPlaceholdersAndEnforcesHttps() {
        val official = "https://github.com/wwek/tef-deck/releases/download/v0.2.0/a.apk"
        assertEquals(
            "https://mirror.example/$official",
            UpdateLogic.mirrorUrl("https://mirror.example/{url}", official),
        )
        assertEquals(
            "https://mirror.example/$official",
            UpdateLogic.mirrorUrl("https://mirror.example", official),
        )
        val enc = UpdateLogic.mirrorUrl("https://mirror.example/fetch?u={urlenc}", official)
        assertTrue(enc.startsWith("https://mirror.example/fetch?u=https%3A%2F%2Fgithub.com"))
        // Reject HTTP mirror, invalid host authority, excessive placeholders, or non-official target URL.
        assertEquals("", UpdateLogic.mirrorUrl("http://mirror.example/{url}", official))
        assertEquals("", UpdateLogic.mirrorUrl("https://{url}", official))
        assertEquals("", UpdateLogic.mirrorUrl("https://user@mirror.example/{url}", official))
        assertEquals("", UpdateLogic.mirrorUrl("https://mirror.example/{url}/{url}/{url}", official))
        assertEquals("", UpdateLogic.mirrorUrl("https://mirror.example/bad url/{url}", official))
        assertEquals("", UpdateLogic.mirrorUrl("https://mirror.example/{url}", "https://evil.example/a.apk"))
        assertTrue(UpdateLogic.mirrorEnabled(UpdateLogic.SOURCE_AUTO, "https://mirror.example/{url}"))
        assertFalse(UpdateLogic.mirrorEnabled(UpdateLogic.SOURCE_GITHUB_ONLY, "https://mirror.example/{url}"))
        assertFalse(UpdateLogic.mirrorEnabled(UpdateLogic.SOURCE_AUTO, ""))
    }

    @Test
    fun checksumForAndExpectedChecksumMatchAndDetectConflicts() {
        val h1 = "a".repeat(64)
        val h2 = "B".repeat(64)
        val sums = "$h1  tef-deck-0.2.0-android-arm64-v8a.apk\r\n$h2 *other.zip\nnot-a-line\n${"c".repeat(63)}  short.bin\n"
        assertEquals(h1, UpdateLogic.checksumFor(sums, "tef-deck-0.2.0-android-arm64-v8a.apk"))
        assertEquals("b".repeat(64), UpdateLogic.checksumFor(sums, "other.zip"))
        assertEquals("", UpdateLogic.checksumFor(sums, "short.bin"))
        assertEquals("", UpdateLogic.checksumFor(sums, "android-arm64-v8a.apk"))

        assertEquals(h1, UpdateLogic.expectedChecksum(sums, "tef-deck-0.2.0-android-arm64-v8a.apk", ""))
        assertEquals(h1, UpdateLogic.expectedChecksum(sums, "tef-deck-0.2.0-android-arm64-v8a.apk", "sha256:$h1"))
        // Disagreement between SHA256SUMS and API digest must be rejected (null).
        assertNull(UpdateLogic.expectedChecksum(sums, "tef-deck-0.2.0-android-arm64-v8a.apk", "sha256:${"d".repeat(64)}"))
        assertEquals("d".repeat(64), UpdateLogic.expectedChecksum("", "tef-deck-0.2.0-android-arm64-v8a.apk", "sha256:${"d".repeat(64)}"))
        assertEquals("", UpdateLogic.expectedChecksum("", "tef-deck-0.2.0-android-arm64-v8a.apk", ""))
    }

    @Test
    fun sha256HexMatchesStandardVector() {
        val expected = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
        assertEquals(expected, UpdateLogic.sha256Hex("abc".toByteArray()))
        val tmp = File.createTempFile("tefdeck-sha", ".bin")
        try {
            tmp.writeBytes("abc".toByteArray())
            assertEquals(expected, UpdateLogic.sha256Hex(tmp))
        } finally {
            tmp.delete()
        }
    }

    @Test
    fun parsesAndroidApkDigestAndSumsUrl() {
        val d = "d".repeat(64)
        val json = """
            {
              "tag_name": "v0.2.0",
              "draft": false,
              "prerelease": false,
              "html_url": "https://github.com/wwek/tef-deck/releases/tag/v0.2.0",
              "body": "Highlights:\n- XDR TCP\n- New UI",
              "assets": [
                {
                  "name": "SHA256SUMS.txt",
                  "browser_download_url": "https://github.com/wwek/tef-deck/releases/download/v0.2.0/SHA256SUMS.txt",
                  "size": 512
                },
                {
                  "name": "tef-deck-0.2.0-android-unsigned.apk",
                  "browser_download_url": "https://github.com/wwek/tef-deck/releases/download/v0.2.0/tef-deck-0.2.0-android-unsigned.apk",
                  "size": 8000000
                },
                {
                  "name": "tef-deck-0.2.0-android-arm64-v8a.apk",
                  "browser_download_url": "https://github.com/wwek/tef-deck/releases/download/v0.2.0/tef-deck-0.2.0-android-arm64-v8a.apk",
                  "size": 9500000,
                  "digest": "sha256:$d"
                }
              ]
            }
        """.trimIndent()

        val rel = UpdateLogic.parseLatestReleaseJson(json)
        assertNotNull(rel)
        assertEquals("v0.2.0", rel!!.tag)
        assertEquals("0.2.0", rel.version)
        assertEquals("tef-deck-0.2.0-android-arm64-v8a.apk", rel.apkName)
        assertEquals(d, rel.digest)
        assertEquals(
            "https://github.com/wwek/tef-deck/releases/download/v0.2.0/SHA256SUMS.txt",
            rel.sumsUrl,
        )
        assertFalse(rel.prerelease)
    }

    @Test
    fun fallsBackToHtmlUrlWhenNoApkAssetPresent() {
        val json = """
            {
              "tag_name": "v0.3.0-beta.1",
              "draft": false,
              "prerelease": true,
              "html_url": "https://github.com/wwek/tef-deck/releases/tag/v0.3.0-beta.1",
              "assets": []
            }
        """.trimIndent()
        val rel = UpdateLogic.parseLatestReleaseJson(json)
        assertNotNull(rel)
        assertEquals("", rel!!.apkName)
        assertEquals("https://github.com/wwek/tef-deck/releases/tag/v0.3.0-beta.1", rel.downloadUrl)
        assertTrue(rel.prerelease)
    }

    @Test
    fun rejectsDraftAndMalformedJson() {
        assertNull(UpdateLogic.parseLatestReleaseJson("not json"))
        assertNull(UpdateLogic.parseLatestReleaseJson("""{"tag_name":"v0.2.0","draft":true}"""))
        assertNull(UpdateLogic.parseLatestReleaseJson("""{"tag_name":"bad","draft":false}"""))
    }

    @Test
    fun throttleAndSkippedVersionPolicyWork() {
        val t0 = 1_700_000_000L
        assertTrue(UpdateLogic.shouldAutoCheck(true, 0L, t0))
        assertFalse(UpdateLogic.shouldAutoCheck(true, t0, t0 + 3600L))
        assertTrue(UpdateLogic.shouldAutoCheck(true, t0, t0 + UpdateLogic.AUTO_CHECK_INTERVAL_SEC))
        assertFalse(UpdateLogic.shouldAutoCheck(false, 0L, t0 + 100_000L))

        val rel = ReleaseInfo(
            tag = "v0.2.0",
            version = "0.2.0",
            notes = "",
            htmlUrl = "https://github.com/wwek/tef-deck/releases/tag/v0.2.0",
            apkName = "",
            downloadUrl = "https://github.com/wwek/tef-deck/releases/tag/v0.2.0",
            assetSize = 0L,
            prerelease = false,
        )
        assertTrue(UpdateLogic.shouldNotifyUpdate("0.1.0", rel, "", manual = false))
        assertFalse(UpdateLogic.shouldNotifyUpdate("0.1.0", rel, "0.2.0", manual = false))
        assertTrue(UpdateLogic.shouldNotifyUpdate("0.1.0", rel, "0.2.0", manual = true))
        assertFalse(UpdateLogic.shouldNotifyUpdate("0.2.0", rel, "", manual = true))
    }
}
