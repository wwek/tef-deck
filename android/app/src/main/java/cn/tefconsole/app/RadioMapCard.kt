package cn.tefconsole.app

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.json.JSONArray
import org.json.JSONObject
import java.util.Locale
import kotlin.math.abs

private data class CoastlinePoly(
    val closed: Boolean,
    val points: List<Pair<Float, Float>>, // (lat, lon)
)

private object CoastlineCache {
    @Volatile
    private var cached: List<CoastlinePoly>? = null

    fun get(): List<CoastlinePoly> {
        cached?.let { return it }
        val parsed = try {
            val arr = JSONArray(NativeBridge.nativeMapCoastlinesJson())
            val out = ArrayList<CoastlinePoly>(arr.length())
            for (i in 0 until arr.length()) {
                val obj = arr.optJSONObject(i) ?: continue
                val closed = obj.optBoolean("closed", true)
                val ptsArr = obj.optJSONArray("pts") ?: continue
                val pts = ArrayList<Pair<Float, Float>>(ptsArr.length())
                for (j in 0 until ptsArr.length()) {
                    val p = ptsArr.optJSONArray(j) ?: continue
                    if (p.length() >= 2) {
                        pts.add(p.optDouble(0).toFloat() to p.optDouble(1).toFloat())
                    }
                }
                if (pts.size >= 2) out.add(CoastlinePoly(closed, pts))
            }
            out
        } catch (_: Throwable) {
            emptyList()
        }
        cached = parsed
        return parsed
    }
}

/**
 * Offline compliant radio contact & APRS map:
 * Pure natural geographic coastlines (no political borders) + Maidenhead grid
 * + real-time solar terminator (Grayline) + FT8/WSPR/APRS contacts, tracks & weather.
 */
@Composable
fun RadioMapCard(
    service: TefSessionService?,
    onFeedback: (String, Boolean) -> Unit,
) {
    var coastlines by remember { mutableStateOf<List<CoastlinePoly>>(emptyList()) }
    var mapJson by remember { mutableStateOf(JSONObject()) }
    var qthInput by remember { mutableStateOf("OM91") }
    val scope = rememberCoroutineScope()

    LaunchedEffect(Unit) {
        coastlines = withContext(Dispatchers.Default) { CoastlineCache.get() }
    }

    LaunchedEffect(service) {
        while (true) {
            if (service != null) {
                val snap = withContext(Dispatchers.Default) { service.mapSnapshot() }
                if (snap.length() > 0) {
                    mapJson = snap
                }
            }
            delay(1500L)
        }
    }

    val homeGrid = mapJson.optString("home_grid", "OM91")
    val hasHome = mapJson.optBoolean("has_home", true)
    val homeLat = mapJson.optDouble("home_lat", 31.5).toFloat()
    val homeLon = mapJson.optDouble("home_lon", 119.0).toFloat()
    val subsolarLat = mapJson.optDouble("subsolar_lat", 0.0).toFloat()
    val termArr = mapJson.optJSONArray("terminator")
    val contactsArr = mapJson.optJSONArray("contacts")
    val stationsArr = mapJson.optJSONArray("aprs_stations")
    val msgsArr = mapJson.optJSONArray("aprs_messages")

    ConsoleCard {
        Row(
            modifier = Modifier.fillMaxWidth(),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.SpaceBetween,
        ) {
            Text(
                stringResource(R.string.map_title),
                color = ConsoleColors.TextPrimary,
                fontSize = 15.sp,
                fontWeight = FontWeight.SemiBold,
            )
            Text(
                "QTH $homeGrid",
                color = ConsoleColors.Accent,
                fontSize = 12.sp,
                fontFamily = FontFamily.Monospace,
            )
        }
        Spacer(Modifier.height(4.dp))
        Text(
            stringResource(R.string.map_compliance_caption),
            color = ConsoleColors.TextMuted,
            fontSize = 11.sp,
        )
        Spacer(Modifier.height(8.dp))

        // Offline Equirectangular Natural Coastline + Grayline + Tracks Canvas.
        Canvas(
            modifier = Modifier
                .fillMaxWidth()
                .height(210.dp)
                .clip(RoundedCornerShape(12.dp))
                .background(Color(0xFF0C141E))
                .border(1.dp, ConsoleColors.Outline, RoundedCornerShape(12.dp)),
        ) {
            val w = size.width
            val h = size.height
            fun proj(lat: Float, lon: Float): Offset {
                val x = ((lon + 180f) / 360f) * w
                val y = ((90f - lat) / 180f) * h
                return Offset(x, y)
            }

            // Lat/Lon & Maidenhead field grid (20 deg lon x 10 deg lat).
            val gridColor = Color(0x286085A8)
            var lon = -160
            while (lon <= 160) {
                val x = ((lon + 180f) / 360f) * w
                drawLine(gridColor, Offset(x, 0f), Offset(x, h), strokeWidth = 1f)
                lon += 20
            }
            var lat = -60
            while (lat <= 60) {
                val y = ((90f - lat) / 180f) * h
                drawLine(gridColor, Offset(0f, y), Offset(w, y), strokeWidth = 1f)
                lat += 30
            }

            // Solar terminator (Grayline).
            if (termArr != null && termArr.length() >= 2) {
                val nightPath = Path()
                val edgeY = if (subsolarLat < 0f) 0f else h
                val first = termArr.optJSONArray(0)
                if (first != null) {
                    val p0 = proj(first.optDouble(0).toFloat(), first.optDouble(1).toFloat())
                    nightPath.moveTo(p0.x, edgeY)
                    nightPath.lineTo(p0.x, p0.y)
                    var prev = p0
                    for (i in 1 until termArr.length()) {
                        val pt = termArr.optJSONArray(i) ?: continue
                        val cur = proj(pt.optDouble(0).toFloat(), pt.optDouble(1).toFloat())
                        nightPath.lineTo(cur.x, cur.y)
                        drawLine(Color(0xC8F5B942), prev, cur, strokeWidth = 2f)
                        prev = cur
                    }
                    nightPath.lineTo(prev.x, edgeY)
                    nightPath.close()
                    drawPath(nightPath, color = Color(0x52040810))
                }
            }

            // Natural geographic coastlines (continents + Mainland China + Taiwan Island + Hainan Island).
            val coastColor = Color(0xCC69A5C6)
            for (poly in coastlines) {
                val pts = poly.points
                for (i in 1 until pts.size) {
                    val p0 = proj(pts[i - 1].first, pts[i - 1].second)
                    val p1 = proj(pts[i].first, pts[i].second)
                    if (abs(p1.x - p0.x) < w * 0.45f) {
                        drawLine(coastColor, p0, p1, strokeWidth = 1.6f)
                    }
                }
                if (poly.closed && pts.size >= 3) {
                    val p0 = proj(pts.last().first, pts.last().second)
                    val p1 = proj(pts.first().first, pts.first().second)
                    if (abs(p1.x - p0.x) < w * 0.45f) {
                        drawLine(coastColor, p0, p1, strokeWidth = 1.6f)
                    }
                }
            }

            val homePt = proj(homeLat, homeLon)
            // Contacts & flight lines.
            if (contactsArr != null) {
                for (i in 0 until contactsArr.length()) {
                    val c = contactsArr.optJSONObject(i) ?: continue
                    val mode = c.optString("mode")
                    val pt = proj(c.optDouble("lat").toFloat(), c.optDouble("lon").toFloat())
                    val col = when (mode) {
                        "WSPR" -> Color(0xFFF5A623)
                        "APRS" -> Color(0xFF34D399)
                        else -> Color(0xFF38BDF8)
                    }
                    if (hasHome && (mode == "FT8" || mode == "WSPR") && abs(pt.x - homePt.x) < w * 0.55f) {
                        drawLine(col.copy(alpha = 0.65f), homePt, pt, strokeWidth = 1.8f)
                    }
                    drawCircle(col, radius = 4.5f, center = pt)
                }
            }

            // APRS station tracks.
            if (stationsArr != null) {
                for (i in 0 until stationsArr.length()) {
                    val st = stationsArr.optJSONObject(i) ?: continue
                    val trk = st.optJSONArray("track")
                    if (trk != null && trk.length() >= 2) {
                        for (j in 1 until trk.length()) {
                            val a = trk.optJSONArray(j - 1) ?: continue
                            val b = trk.optJSONArray(j) ?: continue
                            val p0 = proj(a.optDouble(0).toFloat(), a.optDouble(1).toFloat())
                            val p1 = proj(b.optDouble(0).toFloat(), b.optDouble(1).toFloat())
                            if (abs(p1.x - p0.x) < w * 0.45f) {
                                drawLine(Color(0xFF34D399), p0, p1, strokeWidth = 2.4f)
                            }
                        }
                    }
                    val stPt = proj(st.optDouble("lat").toFloat(), st.optDouble("lon").toFloat())
                    drawCircle(Color(0xFF34D399), radius = 5.5f, center = stPt)
                }
            }

            // Home QTH marker.
            if (hasHome) {
                drawCircle(Color(0xFFFBBF24), radius = 8f, center = homePt, style = Stroke(width = 2.2f))
                drawCircle(Color(0xFFFBBF24), radius = 3.5f, center = homePt)
            }
        }

        Spacer(Modifier.height(10.dp))
        Row(
            modifier = Modifier.fillMaxWidth(),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            OutlinedTextField(
                value = qthInput,
                onValueChange = { if (it.length <= 6) qthInput = it.uppercase(Locale.US) },
                label = { Text(stringResource(R.string.map_qth_hint), fontSize = 11.sp) },
                singleLine = true,
                modifier = Modifier.weight(1f),
            )
            SecondaryButton(
                text = stringResource(R.string.map_set_qth),
                onClick = {
                    val targetGrid = qthInput
                    scope.launch {
                        val ok = withContext(Dispatchers.Default) {
                            service?.setHomeGrid(targetGrid) == true
                        }
                        onFeedback(
                            if (ok) "QTH -> $targetGrid" else "Invalid Maidenhead grid (e.g. OM91)",
                            !ok,
                        )
                        if (ok && service != null) {
                            val snap = withContext(Dispatchers.Default) { service.mapSnapshot() }
                            if (snap.length() > 0) mapJson = snap
                        }
                    }
                },
                height = 38.dp,
            )
            SubtleButton(
                text = stringResource(R.string.action_clear),
                onClick = {
                    scope.launch {
                        val snap = withContext(Dispatchers.Default) {
                            service?.clearRadioMap()
                            service?.mapSnapshot() ?: JSONObject()
                        }
                        mapJson = snap
                    }
                },
            )
        }

        val contactCount = contactsArr?.length() ?: 0
        val stationCount = stationsArr?.length() ?: 0
        val msgCount = msgsArr?.length() ?: 0
        Spacer(Modifier.height(8.dp))
        Text(
            stringResource(R.string.map_stats_summary, contactCount, stationCount, msgCount),
            color = ConsoleColors.TextSecondary,
            fontSize = 12.sp,
            fontFamily = FontFamily.Monospace,
        )

        // Structured contacts list (DXCC Entity / Region terminology).
        if (contactsArr != null && contactCount > 0) {
            Spacer(Modifier.height(6.dp))
            val start = (contactCount - 8).coerceAtLeast(0)
            for (i in contactCount - 1 downTo start) {
                val c = contactsArr.optJSONObject(i) ?: continue
                val entity = c.optString("dxcc_entity")
                val line = buildString {
                    append("[${c.optString("mode")}] ${c.optString("callsign")} ${c.optString("grid")}")
                    append(String.format(Locale.US, " · %.0f km %.0f°", c.optDouble("distance_km"), c.optDouble("bearing_deg")))
                    if (entity.isNotEmpty()) append(" · $entity")
                }
                Text(
                    line,
                    color = ConsoleColors.TextPrimary,
                    fontSize = 11.sp,
                    fontFamily = FontFamily.Monospace,
                    modifier = Modifier.padding(vertical = 2.dp),
                )
            }
        }

        // APRS weather & message cards.
        if (stationsArr != null && stationCount > 0) {
            Spacer(Modifier.height(6.dp))
            DividerLine()
            for (i in 0 until stationCount.coerceAtMost(6)) {
                val st = stationsArr.optJSONObject(i) ?: continue
                val wx = st.optJSONObject("weather")
                val wxStr = if (wx != null && wx.optBoolean("valid")) {
                    buildString {
                        if (wx.optBoolean("has_temp_c")) append(String.format(Locale.US, "%.1f°C ", wx.optDouble("temp_c")))
                        if (wx.optBoolean("has_humidity")) append("${wx.optInt("humidity")}% ")
                        if (wx.optBoolean("has_pressure_hpa")) append(String.format(Locale.US, "%.1fhPa", wx.optDouble("pressure_hpa")))
                    }.trim()
                } else ""
                Text(
                    "APRS ${st.optString("callsign")} (${st.optString("grid")}) ${if (wxStr.isNotEmpty()) "· WX $wxStr" else st.optString("comment")}",
                    color = Color(0xFF34D399),
                    fontSize = 11.sp,
                    fontFamily = FontFamily.Monospace,
                    modifier = Modifier.padding(vertical = 2.dp),
                )
            }
        }
        if (msgsArr != null && msgCount > 0) {
            Spacer(Modifier.height(4.dp))
            val start = (msgCount - 4).coerceAtLeast(0)
            for (i in msgCount - 1 downTo start) {
                val m = msgsArr.optJSONObject(i) ?: continue
                Text(
                    "MSG ${m.optString("from")} → ${m.optString("to")}: ${m.optString("text")}",
                    color = ConsoleColors.TextSecondary,
                    fontSize = 11.sp,
                    fontFamily = FontFamily.Monospace,
                )
            }
        }
    }
}
