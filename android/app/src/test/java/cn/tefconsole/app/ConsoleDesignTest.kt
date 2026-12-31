package cn.tefconsole.app

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class ConsoleDesignTest {
    @Test
    fun normalizeDbfLevelUsesTrueDbfDynamicRange() {
        // 0 dBf noise floor must NOT peg the meter at 100% (legacy dBm bug).
        val zero = normalizeDbfLevel(0.0)
        assertTrue("0 dBf should be low on meter, was $zero", zero in 0.09f..0.13f)
        assertEquals(0f, normalizeDbfLevel(-10.0), 0.001f)
        assertEquals(0f, normalizeDbfLevel(-40.0), 0.001f)
        assertEquals(0.5f, normalizeDbfLevel(35.0), 0.01f)
        assertEquals(1f, normalizeDbfLevel(80.0), 0.001f)
        assertEquals(1f, normalizeDbfLevel(95.0), 0.001f)
        // Non-finite values must degrade safely to 0f without NaN propagation.
        assertEquals(0f, normalizeDbfLevel(Double.NaN), 0.001f)
        assertEquals(0f, normalizeDbfLevel(Double.POSITIVE_INFINITY), 0.001f)
        assertEquals(0f, normalizeDbfLevel(Double.NEGATIVE_INFINITY), 0.001f)
    }

    @Test
    fun parseFrequencyInputHandlesMhzAndKhzSmartly() {
        assertEquals(87_500_000, parseFrequencyInputToHz("87.5", "FM"))
        assertEquals(103_900_000, parseFrequencyInputToHz("103.9", "FM"))
        assertEquals(87_500_000, parseFrequencyInputToHz("87500", "FM"))
        assertEquals(118_125_000, parseFrequencyInputToHz("118.125", "AIR"))
        assertEquals(999_000, parseFrequencyInputToHz("999", "MW"))
        assertEquals(531_500, parseFrequencyInputToHz("531.5", "MW"))
        assertEquals(198_500, parseFrequencyInputToHz("198.5", "LW"))
        assertEquals(7_074_000, parseFrequencyInputToHz("7.074", "SW"))
        assertEquals(7_074_000, parseFrequencyInputToHz("7074", "SW"))
        assertNull(parseFrequencyInputToHz("", "FM"))
        assertNull(parseFrequencyInputToHz("abc", "FM"))

        // Extended dead zones must be rejected.
        assertNull(parseFrequencyInputToHz("4", "LW", extended = true))
        assertNull(parseFrequencyInputToHz("35.0", "FM", extended = true))
        assertNull(parseFrequencyInputToHz("400.0", "AIR", extended = true))
        assertEquals(5_000, parseFrequencyInputToHz("5", "LW", extended = true))
        assertEquals(46_000_000, parseFrequencyInputToHz("46.0", "FM", extended = true))

        // Standard XDR mode clamps to rated broadcast bands.
        assertEquals(64_000_000, parseFrequencyInputToHz("50.0", "FM", extended = false))
        assertEquals(108_000_000, parseFrequencyInputToHz("120.0", "FM", extended = false))
        assertEquals(144_000, parseFrequencyInputToHz("100", "LW", extended = false))
        assertEquals(519_000, parseFrequencyInputToHz("600", "LW", extended = false))
    }

    @Test
    fun extendedFrequencyAndStepTuneRespectDeadZonesAndBounds() {
        assertTrue(isExtendedFrequencyHz(100_000))
        assertFalse(isExtendedFrequencyHz(144_000))
        assertFalse(isExtendedFrequencyHz(108_000_000))
        assertFalse(isExtendedFrequencyHz(137_000_000))
        assertTrue(isExtendedFrequencyHz(144_800_000))
        assertTrue(isExtendedFrequencyHz(50_313_000))

        // Extended stepping jumps over 32.767..45.999 MHz dead zone and clamps outer bounds.
        assertEquals(46_000_000, computeSteppedFrequencyHz(32_766_000, 1, 5_000, "SW", extended = true))
        assertEquals(32_766_000, computeSteppedFrequencyHz(46_000_000, -1, 100_000, "FM", extended = true))
        assertEquals(5_000, computeSteppedFrequencyHz(5_000, -1, 1_000, "LW", extended = true))
        assertEquals(327_100_000, computeSteppedFrequencyHz(327_100_000, 1, 100_000, "AIR", extended = true))

        // Standard XDR stepping clamps to rated band limits.
        assertEquals(108_000_000, computeSteppedFrequencyHz(108_000_000, 1, 100_000, "FM", extended = false))
        assertEquals(64_000_000, computeSteppedFrequencyHz(64_000_000, -1, 100_000, "FM", extended = false))
        assertEquals(520_000, computeSteppedFrequencyHz(520_000, -1, 9_000, "MW", extended = false))
    }

    @Test
    fun convertSignalFromDbfUsesStandardFmDx75OhmReference() {
        assertEquals(60.0, convertSignalFromDbf(60.0, 0), 1e-6)
        assertEquals(48.8, convertSignalFromDbf(60.0, 1), 1e-6)
        assertEquals(-60.0, convertSignalFromDbf(60.0, 2), 1e-6)
        assertEquals(0.0, convertSignalFromDbf(Double.NaN, 1), 1e-6)
        assertEquals("dBf", signalUnitLabel(0))
        assertEquals("dB\u00B5V", signalUnitLabel(1))
        assertEquals("dBm", signalUnitLabel(2))
    }

    @Test
    fun visibleSpectrumBinsSlicesAudioRangeWithout4xOffset() {
        // 257 bins covering 0..24 kHz (93.75 Hz/bin). Audio view (0..6 kHz) must slice to 65 bins (0..64).
        val visibleAudio = computeVisibleSpectrumBins(
            totalBins = 257,
            specIqMode = false,
            sigMode = 0,
            viewMaxHz = 6000f,
            specFullMaxHz = 24000f,
        )
        assertEquals(65, visibleAudio)
        // 1500 Hz is 25% of 0..6 kHz -> bin 16 (16 * 93.75 = 1500 Hz), NOT bin 64 (6000 Hz).
        assertEquals(16, probeSpectrumBinIndex(0.25f, visibleAudio))
        // 3000 Hz is 50% of 0..6 kHz -> bin 32 (32 * 93.75 = 3000 Hz), NOT bin 128 (12 kHz).
        assertEquals(32, probeSpectrumBinIndex(0.5f, visibleAudio))
        assertEquals(64, probeSpectrumBinIndex(1.0f, visibleAudio))

        // Disc/IF (sigMode == 2, 0..24 kHz) and IQ mode retain all 257 bins.
        assertEquals(257, computeVisibleSpectrumBins(257, specIqMode = false, sigMode = 2, viewMaxHz = 24000f, specFullMaxHz = 24000f))
        assertEquals(257, computeVisibleSpectrumBins(257, specIqMode = true, sigMode = 1, viewMaxHz = 20000f, specFullMaxHz = 20000f))

        // Degenerate / non-finite inputs clamp cleanly.
        assertEquals(0, computeVisibleSpectrumBins(1, false, 0, 6000f, 24000f))
        assertEquals(0, probeSpectrumBinIndex(Float.NaN, visibleAudio))
        assertEquals(64, probeSpectrumBinIndex(2.5f, visibleAudio))
    }
}
