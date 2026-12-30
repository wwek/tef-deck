package cn.tefconsole.app

import org.junit.Assert.assertEquals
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
}
