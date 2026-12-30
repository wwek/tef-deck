#include "tefconsole/engine/radio_map.h"

#include "tefconsole/engine/callsign_lookup.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace tefconsole::engine {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDegToRad = kPi / 180.0;
constexpr double kRadToDeg = 180.0 / kPi;
constexpr double kEarthRadiusKm = 6371.0;

std::string toUpperTrim(const std::string& s)
{
    size_t b = 0;
    while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    size_t e = s.size();
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    std::string out;
    out.reserve(e - b);
    for (size_t i = b; i < e; ++i) {
        out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(s[i]))));
    }
    return out;
}

std::string lookupDxccEntity(const std::string& call)
{
    CallsignInfo info;
    if (lookupCallsign(call, &info)) {
        return info.entity;
    }
    return {};
}

// --- Pure Natural Geographic Coastlines (Equirectangular lat/lon) ---
// Strictly natural land/island shorelines ONLY. Zero political borders.

// Eurasia mainland (including detailed China eastern/southern coastline, Korea, Indochina, India,
// Arabian Peninsula, Mediterranean, Europe, Scandinavia, Siberia).
constexpr GeoPoint kEurasiaMainland[] = {
    // Chukotka & Russian Far East -> Primorye -> Korean Peninsula -> China Coast
    {66.0, 170.0}, {64.5, 178.0}, {60.0, 165.0}, {56.0, 162.0}, {51.0, 156.8},
    {59.5, 151.0}, {59.0, 141.0}, {54.0, 138.0}, {51.5, 140.8}, {46.0, 137.8},
    {42.8, 133.0}, {42.4, 130.6},
    // Korean Peninsula
    {39.5, 127.5}, {37.5, 129.1}, {35.1, 129.1}, {34.7, 126.4}, {37.5, 126.6}, {39.8, 124.3},
    // Mainland China coastline: Yalu -> Liaodong -> Bohai -> Shandong -> Jiangsu -> Yangtze ->
    // Zhejiang -> Fujian -> Guangdong -> Pearl River -> Leizhou -> Beibu Gulf
    {39.8, 124.1}, {38.8, 121.2}, {40.7, 122.1}, {40.7, 120.8}, {39.9, 119.6},
    {39.0, 117.7}, {38.1, 118.9}, {37.5, 121.4}, {37.4, 122.7}, {36.8, 122.3},
    {36.0, 120.3}, {35.1, 119.4}, {34.5, 119.8}, {33.0, 120.9}, {31.8, 121.9},
    {30.9, 121.9}, {30.2, 121.2}, {29.9, 122.1}, {28.5, 121.6}, {27.2, 120.5},
    {26.1, 119.6}, {25.3, 119.4}, {24.5, 118.1}, {23.6, 117.3}, {23.3, 116.7},
    {22.7, 115.4}, {22.3, 114.2}, {22.1, 113.5}, {21.5, 111.8}, {21.0, 110.5},
    {20.2, 109.9}, {21.4, 109.1}, {21.5, 108.0},
    // Vietnam -> Indochina -> Malay Peninsula
    {20.8, 106.7}, {18.5, 105.7}, {16.1, 108.2}, {12.2, 109.2}, {10.4, 107.1},
    {8.6, 104.8},  {10.5, 103.5}, {13.4, 100.6}, {9.0, 99.9},   {5.4, 103.1},
    {1.3, 103.8},  {3.0, 101.3},  {7.5, 99.2},   {14.0, 98.1},  {16.5, 97.6},
    {16.0, 94.3},  {20.8, 92.3},
    // Bangladesh -> India -> Pakistan
    {22.3, 91.8},  {21.6, 88.2},  {19.8, 85.8},  {16.5, 81.8},  {13.1, 80.3},
    {8.1, 77.5},   {10.0, 76.2},  {15.4, 73.8},  {19.0, 72.8},  {22.5, 69.0},
    {24.8, 67.0},  {25.2, 62.3},
    // Iran -> Persian Gulf -> Arabian Peninsula -> Red Sea -> Sinai
    {25.3, 57.8},  {27.1, 56.3},  {30.0, 48.5},  {26.3, 50.1},  {25.3, 55.3},
    {22.5, 59.8},  {17.0, 54.1},  {12.8, 45.0},  {12.7, 43.4},  {21.5, 39.2},
    {28.0, 34.7},  {29.5, 34.9},  {27.8, 34.2},  {30.0, 32.5},  {31.3, 32.3},
    // Levant -> Anatolia -> Black Sea -> Balkans -> Italy -> Iberia
    {31.3, 34.2},  {33.9, 35.5},  {36.6, 36.1},  {36.8, 30.7},  {38.4, 27.1},
    {40.0, 26.2},  {41.2, 29.1},  {41.5, 36.0},  {41.6, 41.6},  {44.5, 38.0},
    {46.5, 38.5},  {45.0, 34.0},  {46.4, 30.7},  {44.2, 28.6},  {41.1, 29.0},
    {40.6, 23.0},  {37.9, 23.7},  {36.5, 22.5},  {39.6, 20.0},  {42.6, 18.1},
    {45.6, 13.8},  {44.0, 12.6},  {40.5, 18.1},  {38.0, 15.7},  {40.8, 14.2},
    {44.4, 8.9},   {43.3, 5.4},   {41.4, 2.2},   {36.8, -2.5},  {36.0, -5.6},
    {37.0, -8.9},  {38.7, -9.2},  {43.4, -8.4},  {43.5, -1.8},
    // France -> Low Countries -> Denmark -> Baltic -> Scandinavia -> Arctic Russia
    {48.4, -4.5},  {49.5, 0.1},   {51.0, 2.5},   {53.0, 4.8},   {53.9, 8.7},
    {57.1, 8.6},   {57.7, 10.6},  {54.5, 10.1},  {54.4, 18.6},  {56.0, 21.0},
    {59.4, 24.7},  {60.2, 29.8},  {60.5, 21.5},  {65.8, 24.1},  {63.8, 20.3},
    {59.3, 18.1},  {55.4, 13.0},  {57.7, 11.9},  {59.9, 10.7},  {58.0, 7.0},
    {62.5, 6.2},   {68.4, 16.0},  {71.1, 25.8},  {70.0, 31.0},  {69.0, 33.1},
    {67.0, 41.0},  {66.0, 44.0},  {68.5, 55.0},  {69.5, 65.0},  {73.0, 70.0},
    {72.0, 81.0},  {77.5, 104.0}, {73.5, 114.0}, {72.0, 130.0}, {71.5, 145.0},
    {69.5, 160.0}, {68.5, 175.0}, {66.0, 170.0},
};

// Taiwan Island (natural shoreline, complete 16-vertex loop).
constexpr GeoPoint kChinaTaiwanIsland[] = {
    {25.29, 121.53}, {25.13, 121.88}, {24.85, 121.86}, {24.45, 121.83},
    {23.98, 121.62}, {23.45, 121.50}, {22.75, 121.15}, {22.02, 120.89},
    {21.90, 120.85}, {22.00, 120.70}, {22.62, 120.27}, {23.02, 120.08},
    {23.56, 120.15}, {24.15, 120.46}, {24.80, 120.92}, {25.18, 121.40},
};

// Hainan Island (natural shoreline, complete 12-vertex loop).
constexpr GeoPoint kChinaHainanIsland[] = {
    {20.04, 110.33}, {19.95, 110.95}, {19.55, 110.85}, {19.15, 110.58},
    {18.70, 110.42}, {18.25, 109.75}, {18.22, 109.30}, {18.45, 108.75},
    {19.10, 108.62}, {19.65, 109.10}, {19.92, 109.68}, {20.02, 110.05},
};

// Japan: Honshu, Hokkaido, Kyushu, Shikoku
constexpr GeoPoint kJapanHonshu[] = {
    {41.4, 140.9}, {40.2, 141.8}, {38.3, 141.5}, {35.7, 140.9}, {35.1, 139.0},
    {34.6, 137.0}, {33.5, 135.8}, {34.5, 135.3}, {34.0, 131.0}, {35.5, 133.2},
    {36.6, 136.6}, {37.9, 139.0}, {40.0, 139.9}, {41.2, 140.4},
};
constexpr GeoPoint kJapanHokkaido[] = {
    {45.5, 141.9}, {44.0, 144.3}, {43.3, 145.6}, {42.0, 143.2}, {41.5, 140.1},
    {43.2, 140.5}, {44.5, 141.6},
};
constexpr GeoPoint kJapanKyushu[] = {
    {33.9, 130.9}, {32.9, 131.9}, {31.1, 130.9}, {31.3, 130.2}, {32.7, 129.8},
    {33.6, 130.3},
};
constexpr GeoPoint kJapanShikoku[] = {
    {34.3, 134.1}, {33.3, 134.2}, {32.8, 132.9}, {33.8, 132.7},
};

// Philippines: Luzon & Mindanao
constexpr GeoPoint kPhilippinesLuzon[] = {
    {18.5, 121.0}, {18.4, 122.2}, {15.5, 121.6}, {13.2, 124.0}, {12.6, 123.9},
    {13.8, 121.1}, {14.6, 120.2}, {16.4, 120.3}, {18.2, 120.5},
};
constexpr GeoPoint kPhilippinesMindanao[] = {
    {9.8, 125.5}, {7.4, 126.5}, {5.6, 125.4}, {6.9, 122.0}, {8.5, 123.8}, {9.4, 125.2},
};

// Maritime Southeast Asia: Sumatra, Java, Borneo, Sulawesi, New Guinea
constexpr GeoPoint kSumatra[] = {
    {5.6, 95.3}, {3.6, 98.7}, {0.5, 103.5}, {-3.0, 105.9}, {-5.9, 105.8},
    {-4.5, 102.5}, {-1.0, 100.3}, {2.0, 98.5}, {4.6, 95.5},
};
constexpr GeoPoint kJava[] = {
    {-6.0, 105.9}, {-6.8, 108.6}, {-7.2, 112.8}, {-8.2, 114.4},
    {-8.4, 111.5}, {-7.7, 108.0}, {-6.9, 106.0},
};
constexpr GeoPoint kBorneo[] = {
    {7.0, 117.0}, {5.2, 119.2}, {1.0, 118.9}, {-3.5, 116.2}, {-3.2, 110.2},
    {1.5, 109.2}, {4.5, 114.0}, {6.2, 116.2},
};
constexpr GeoPoint kSulawesi[] = {
    {1.5, 125.1}, {-1.0, 123.5}, {-4.8, 122.6}, {-5.6, 119.5}, {-2.8, 118.8}, {1.0, 120.8},
};
constexpr GeoPoint kNewGuinea[] = {
    {-1.2, 131.0}, {-2.5, 140.5}, {-6.0, 147.8}, {-10.5, 150.7}, {-9.5, 147.0},
    {-8.8, 141.0}, {-5.0, 137.0}, {-3.2, 133.5},
};

// Sri Lanka & Sakhalin
constexpr GeoPoint kSriLanka[] = {
    {9.8, 80.1}, {8.5, 81.2}, {6.0, 80.8}, {6.1, 80.1}, {7.8, 79.8},
};
constexpr GeoPoint kSakhalin[] = {
    {54.4, 142.7}, {50.5, 143.8}, {46.0, 143.4}, {46.2, 141.9}, {51.5, 142.1},
};

// Australia, Tasmania, New Zealand
constexpr GeoPoint kAustralia[] = {
    {-12.4, 130.8}, {-12.0, 136.8}, {-15.5, 136.0}, {-17.0, 140.8}, {-10.7, 142.5},
    {-19.2, 146.8}, {-23.8, 151.3}, {-27.5, 153.2}, {-33.9, 151.3}, {-37.5, 149.9},
    {-38.6, 145.0}, {-35.0, 138.5}, {-32.0, 132.0}, {-33.9, 121.9}, {-35.0, 117.9},
    {-32.0, 115.8}, {-25.5, 113.5}, {-21.8, 114.1}, {-18.0, 122.2}, {-14.0, 126.5},
};
constexpr GeoPoint kTasmania[] = {
    {-40.8, 144.8}, {-41.0, 148.3}, {-43.5, 147.3}, {-43.2, 145.5},
};
constexpr GeoPoint kNewZealandNorth[] = {
    {-34.4, 173.0}, {-37.7, 178.5}, {-41.5, 175.3}, {-41.3, 174.7}, {-39.1, 173.8}, {-36.8, 174.4},
};
constexpr GeoPoint kNewZealandSouth[] = {
    {-40.6, 172.7}, {-41.7, 174.2}, {-45.8, 170.6}, {-46.6, 168.4}, {-45.5, 166.7}, {-42.5, 171.2},
};

// British Isles & Iceland
constexpr GeoPoint kGreatBritain[] = {
    {58.6, -3.1}, {57.6, -1.8}, {55.8, -2.0}, {52.8, 1.7}, {51.1, 1.4},
    {50.1, -5.5}, {51.7, -5.0}, {53.4, -3.0}, {55.8, -5.0}, {58.5, -5.1},
};
constexpr GeoPoint kIreland[] = {
    {55.3, -7.3}, {53.3, -6.2}, {51.5, -9.5}, {53.3, -10.0}, {54.8, -8.5},
};
constexpr GeoPoint kIceland[] = {
    {66.2, -23.5}, {66.3, -15.0}, {64.2, -14.5}, {63.4, -19.0}, {64.1, -22.7},
};

// Africa & Madagascar
constexpr GeoPoint kAfrica[] = {
    {35.8, -5.8},  {36.8, 3.0},   {37.2, 10.2},  {32.9, 13.2},  {31.2, 29.9},
    {30.0, 32.5},  {22.0, 37.0},  {15.5, 40.0},  {11.8, 43.2},  {11.9, 51.3},
    {2.0, 45.3},   {-4.0, 39.7},  {-10.5, 40.5}, {-19.8, 34.9}, {-26.0, 32.9},
    {-33.9, 25.6}, {-34.8, 20.0}, {-33.9, 18.4}, {-26.5, 15.1}, {-17.2, 11.8},
    {-6.0, 12.3},  {4.0, 9.2},    {6.4, 3.4},    {4.8, -2.0},   {4.4, -7.7},
    {8.5, -13.2},  {14.7, -17.5}, {21.0, -17.0}, {28.0, -12.8}, {33.6, -7.6},
};
constexpr GeoPoint kMadagascar[] = {
    {-12.0, 49.3}, {-15.5, 50.4}, {-25.0, 47.0}, {-25.5, 45.1}, {-20.0, 44.3}, {-15.7, 46.3},
};

// North America, Central America, Greenland, Cuba
constexpr GeoPoint kNorthAmerica[] = {
    {71.3, -156.8}, {70.0, -140.0}, {69.0, -125.0}, {68.0, -95.0}, {63.0, -90.0},
    {55.0, -82.0},  {61.0, -77.0},  {62.0, -64.0},  {53.0, -55.7}, {47.0, -60.0},
    {44.6, -63.6},  {43.5, -70.2},  {40.7, -74.0},  {35.2, -75.5}, {30.5, -81.4},
    {25.2, -80.3},  {25.8, -81.6},  {29.9, -84.0},  {29.2, -90.0}, {26.0, -97.1},
    {19.2, -96.1},  {21.2, -86.8},  {16.0, -88.2},  {15.0, -83.2}, {9.4, -79.9},
    {8.4, -78.0},   {7.5, -80.5},   {10.0, -85.7},  {14.5, -92.2}, {16.8, -99.9},
    {20.5, -105.6}, {24.0, -107.0}, {31.5, -114.5}, {23.0, -109.9}, {28.0, -114.2},
    {32.5, -117.1}, {37.8, -122.5}, {42.0, -124.3}, {48.4, -124.7}, {54.0, -130.0},
    {59.5, -139.7}, {61.0, -150.0}, {55.0, -162.5}, {60.0, -165.0}, {65.6, -168.0},
    {69.0, -163.5},
};
constexpr GeoPoint kGreenland[] = {
    {83.0, -35.0}, {81.0, -18.0}, {70.0, -22.0}, {60.0, -44.0},
    {65.0, -52.5}, {76.0, -68.5}, {82.0, -58.0},
};
constexpr GeoPoint kCuba[] = {
    {21.9, -84.9}, {23.1, -82.4}, {22.0, -78.0}, {20.2, -74.1}, {19.9, -77.7}, {21.8, -82.8},
};

// South America
constexpr GeoPoint kSouthAmerica[] = {
    {11.0, -75.0},  {10.5, -67.0},  {8.5, -60.0},   {5.0, -52.0},   {0.0, -49.5},
    {-5.8, -35.2},  {-13.0, -38.5}, {-22.9, -43.2}, {-33.7, -53.4}, {-38.0, -57.5},
    {-43.0, -65.0}, {-52.4, -68.4}, {-55.0, -67.0}, {-54.5, -72.0}, {-46.0, -75.5},
    {-36.8, -73.1}, {-23.6, -70.4}, {-18.4, -70.3}, {-12.0, -77.1}, {-4.8, -81.3},
    {1.0, -79.8},   {8.4, -78.0},
};

// Antarctica (simplified coastal ring, non-political ice shelf boundary)
constexpr GeoPoint kAntarctica[] = {
    {-72.0, -180.0}, {-74.0, -135.0}, {-71.0, -90.0}, {-64.0, -58.0},
    {-72.0, -30.0},  {-70.0, 0.0},    {-68.5, 45.0},  {-67.0, 90.0},
    {-67.0, 135.0},  {-72.0, 170.0},  {-72.0, 180.0},
};

template <size_t N>
CoastlineFeature makeFeature(const char* id, const GeoPoint (&pts)[N], bool closed = true)
{
    return CoastlineFeature {id, closed, pts, N};
}

} // namespace

const std::vector<CoastlineFeature>& naturalCoastlines()
{
    static const std::vector<CoastlineFeature> kFeatures = {
        makeFeature("eurasia_mainland", kEurasiaMainland, true),
        makeFeature("china_taiwan_island", kChinaTaiwanIsland, true),
        makeFeature("china_hainan_island", kChinaHainanIsland, true),
        makeFeature("japan_honshu", kJapanHonshu, true),
        makeFeature("japan_hokkaido", kJapanHokkaido, true),
        makeFeature("japan_kyushu", kJapanKyushu, true),
        makeFeature("japan_shikoku", kJapanShikoku, true),
        makeFeature("philippines_luzon", kPhilippinesLuzon, true),
        makeFeature("philippines_mindanao", kPhilippinesMindanao, true),
        makeFeature("sumatra", kSumatra, true),
        makeFeature("java", kJava, true),
        makeFeature("borneo", kBorneo, true),
        makeFeature("sulawesi", kSulawesi, true),
        makeFeature("new_guinea", kNewGuinea, true),
        makeFeature("sri_lanka", kSriLanka, true),
        makeFeature("sakhalin", kSakhalin, true),
        makeFeature("australia", kAustralia, true),
        makeFeature("tasmania", kTasmania, true),
        makeFeature("new_zealand_north", kNewZealandNorth, true),
        makeFeature("new_zealand_south", kNewZealandSouth, true),
        makeFeature("great_britain", kGreatBritain, true),
        makeFeature("ireland", kIreland, true),
        makeFeature("iceland", kIceland, true),
        makeFeature("africa", kAfrica, true),
        makeFeature("madagascar", kMadagascar, true),
        makeFeature("north_america", kNorthAmerica, true),
        makeFeature("greenland", kGreenland, true),
        makeFeature("cuba", kCuba, true),
        makeFeature("south_america", kSouthAmerica, true),
        makeFeature("antarctica", kAntarctica, false),
    };
    return kFeatures;
}

bool isValidMaidenhead(const std::string& raw)
{
    const std::string g = toUpperTrim(raw);
    if (g.size() != 4 && g.size() != 6) {
        return false;
    }
    if (g == "RR73" || g == "RRR") {
        return false;
    }
    if (g[0] < 'A' || g[0] > 'R' || g[1] < 'A' || g[1] > 'R') {
        return false;
    }
    if (g[2] < '0' || g[2] > '9' || g[3] < '0' || g[3] > '9') {
        return false;
    }
    if (g.size() == 6) {
        if (g[4] < 'A' || g[4] > 'X' || g[5] < 'A' || g[5] > 'X') {
            return false;
        }
    }
    return true;
}

bool maidenheadToLatLon(const std::string& raw, double* out_lat, double* out_lon)
{
    const std::string g = toUpperTrim(raw);
    if (!isValidMaidenhead(g)) {
        return false;
    }
    double lon = -180.0 + static_cast<double>(g[0] - 'A') * 20.0 +
                 static_cast<double>(g[2] - '0') * 2.0;
    double lat = -90.0 + static_cast<double>(g[1] - 'A') * 10.0 +
                 static_cast<double>(g[3] - '0') * 1.0;
    if (g.size() == 6) {
        lon += (static_cast<double>(g[4] - 'A') + 0.5) * (2.0 / 24.0);
        lat += (static_cast<double>(g[5] - 'A') + 0.5) * (1.0 / 24.0);
    } else {
        lon += 1.0;
        lat += 0.5;
    }
    if (out_lat != nullptr) *out_lat = lat;
    if (out_lon != nullptr) *out_lon = lon;
    return true;
}

std::string latLonToMaidenhead(double lat, double lon, int precision)
{
    if (!std::isfinite(lat) || !std::isfinite(lon)) {
        return {};
    }
    lat = std::clamp(lat, -89.9999, 89.9999);
    while (lon < -180.0) lon += 360.0;
    while (lon >= 180.0) lon -= 360.0;

    const double adj_lon = lon + 180.0;
    const double adj_lat = lat + 90.0;
    const int f_lon = std::clamp(static_cast<int>(std::floor(adj_lon / 20.0)), 0, 17);
    const int f_lat = std::clamp(static_cast<int>(std::floor(adj_lat / 10.0)), 0, 17);
    const double rem_lon = adj_lon - f_lon * 20.0;
    const double rem_lat = adj_lat - f_lat * 10.0;
    const int s_lon = std::clamp(static_cast<int>(std::floor(rem_lon / 2.0)), 0, 9);
    const int s_lat = std::clamp(static_cast<int>(std::floor(rem_lat / 1.0)), 0, 9);

    std::string out;
    out.push_back(static_cast<char>('A' + f_lon));
    out.push_back(static_cast<char>('A' + f_lat));
    out.push_back(static_cast<char>('0' + s_lon));
    out.push_back(static_cast<char>('0' + s_lat));
    if (precision >= 6) {
        const double sub_lon = (rem_lon - s_lon * 2.0) * 12.0;
        const double sub_lat = (rem_lat - s_lat * 1.0) * 24.0;
        const int ss_lon = std::clamp(static_cast<int>(std::floor(sub_lon)), 0, 23);
        const int ss_lat = std::clamp(static_cast<int>(std::floor(sub_lat)), 0, 23);
        out.push_back(static_cast<char>('a' + ss_lon));
        out.push_back(static_cast<char>('a' + ss_lat));
    }
    return out;
}

double greatCircleDistanceKm(double lat1, double lon1, double lat2, double lon2)
{
    const double p1 = lat1 * kDegToRad;
    const double p2 = lat2 * kDegToRad;
    const double dp = (lat2 - lat1) * kDegToRad;
    const double dl = (lon2 - lon1) * kDegToRad;
    const double a = std::sin(dp * 0.5) * std::sin(dp * 0.5) +
                     std::cos(p1) * std::cos(p2) * std::sin(dl * 0.5) * std::sin(dl * 0.5);
    const double c = 2.0 * std::atan2(std::sqrt(std::max(0.0, a)),
                                      std::sqrt(std::max(0.0, 1.0 - a)));
    return kEarthRadiusKm * c;
}

double greatCircleBearingDeg(double lat1, double lon1, double lat2, double lon2)
{
    const double p1 = lat1 * kDegToRad;
    const double p2 = lat2 * kDegToRad;
    const double dl = (lon2 - lon1) * kDegToRad;
    const double y = std::sin(dl) * std::cos(p2);
    const double x = std::cos(p1) * std::sin(p2) - std::sin(p1) * std::cos(p2) * std::cos(dl);
    double deg = std::atan2(y, x) * kRadToDeg;
    deg = std::fmod(deg + 360.0, 360.0);
    return deg;
}

std::vector<std::vector<GeoPoint>> sampleGreatCirclePath(double lat1, double lon1,
                                                         double lat2, double lon2,
                                                         int segments)
{
    segments = std::clamp(segments, 4, 128);
    auto toVec = [](double lat, double lon, double* x, double* y, double* z) {
        const double p = lat * kDegToRad;
        const double l = lon * kDegToRad;
        *x = std::cos(p) * std::cos(l);
        *y = std::cos(p) * std::sin(l);
        *z = std::sin(p);
    };
    double x1, y1, z1, x2, y2, z2;
    toVec(lat1, lon1, &x1, &y1, &z1);
    toVec(lat2, lon2, &x2, &y2, &z2);
    const double dot = std::clamp(x1 * x2 + y1 * y2 + z1 * z2, -1.0, 1.0);
    const double omega = std::acos(dot);

    std::vector<std::vector<GeoPoint>> chains;
    std::vector<GeoPoint> current;
    current.reserve(static_cast<size_t>(segments) + 1);

    for (int i = 0; i <= segments; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(segments);
        double x = 0.0, y = 0.0, z = 0.0;
        if (omega < 1e-6) {
            x = x1 + (x2 - x1) * t;
            y = y1 + (y2 - y1) * t;
            z = z1 + (z2 - z1) * t;
        } else {
            const double sin_o = std::sin(omega);
            const double a = std::sin((1.0 - t) * omega) / sin_o;
            const double b = std::sin(t * omega) / sin_o;
            x = a * x1 + b * x2;
            y = a * y1 + b * y2;
            z = a * z1 + b * z2;
        }
        const double norm = std::sqrt(x * x + y * y + z * z);
        if (norm > 1e-12) {
            x /= norm;
            y /= norm;
            z /= norm;
        }
        GeoPoint pt {
            std::asin(std::clamp(z, -1.0, 1.0)) * kRadToDeg,
            std::atan2(y, x) * kRadToDeg,
        };
        if (!current.empty() && std::fabs(pt.lon - current.back().lon) > 180.0) {
            chains.push_back(std::move(current));
            current.clear();
        }
        current.push_back(pt);
    }
    if (!current.empty()) {
        chains.push_back(std::move(current));
    }
    return chains;
}

SolarTerminator computeSolarTerminator(int64_t utc_epoch_sec, int lon_steps)
{
    lon_steps = std::clamp(lon_steps, 18, 360);
    // Julian Day from Unix epoch (1970-01-01T00:00:00Z = JD 2440587.5)
    const double jd = static_cast<double>(utc_epoch_sec) / 86400.0 + 2440587.5;
    const double n = jd - 2451545.0; // days since J2000.0
    const double mean_lon = std::fmod(280.460 + 0.9856474 * n, 360.0);
    const double mean_anom = std::fmod(357.528 + 0.9856003 * n, 360.0) * kDegToRad;
    const double ecl_lon =
        (mean_lon + 1.915 * std::sin(mean_anom) + 0.020 * std::sin(2.0 * mean_anom)) * kDegToRad;
    const double obliquity = (23.439 - 0.0000004 * n) * kDegToRad;
    const double sin_dec = std::sin(obliquity) * std::sin(ecl_lon);
    const double dec_rad = std::asin(std::clamp(sin_dec, -1.0, 1.0));

    // Subsolar longitude from UTC time of day + equation of time approximation.
    const double ra_rad =
        std::atan2(std::cos(obliquity) * std::sin(ecl_lon), std::cos(ecl_lon));
    const double gmst_deg = std::fmod(280.46061837 + 360.98564736629 * n, 360.0);
    double sub_lon = (ra_rad * kRadToDeg) - gmst_deg;
    while (sub_lon > 180.0) sub_lon -= 360.0;
    while (sub_lon < -180.0) sub_lon += 360.0;

    SolarTerminator out;
    out.subsolar_lat = dec_rad * kRadToDeg;
    out.subsolar_lon = sub_lon;
    out.curve.reserve(static_cast<size_t>(lon_steps) + 1);

    const double tan_dec = std::tan(dec_rad);
    for (int i = 0; i <= lon_steps; ++i) {
        const double lon = -180.0 + 360.0 * static_cast<double>(i) / static_cast<double>(lon_steps);
        const double ha = (lon - sub_lon) * kDegToRad;
        double lat_deg = 0.0;
        if (std::fabs(tan_dec) < 1e-6) {
            lat_deg = std::cos(ha) >= 0.0 ? 89.0 : -89.0;
        } else {
            lat_deg = std::atan(-std::cos(ha) / tan_dec) * kRadToDeg;
        }
        out.curve.push_back(GeoPoint {std::clamp(lat_deg, -89.5, 89.5), lon});
    }
    return out;
}

RadioMapStore::RadioMapStore()
{
    double lat = 31.5, lon = 119.0;
    if (maidenheadToLatLon(home_grid_, &lat, &lon)) {
        home_ = GeoPoint {lat, lon};
        has_home_ = true;
    }
}

bool RadioMapStore::setHomeGrid(const std::string& grid)
{
    double lat = 0.0, lon = 0.0;
    if (!maidenheadToLatLon(grid, &lat, &lon)) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    home_grid_ = toUpperTrim(grid);
    home_ = GeoPoint {lat, lon};
    has_home_ = true;
    recomputeDistancesLocked();
    return true;
}

void RadioMapStore::setHomeLatLon(double lat, double lon)
{
    if (!std::isfinite(lat) || !std::isfinite(lon)) {
        return;
    }
    lat = std::clamp(lat, -90.0, 90.0);
    while (lon < -180.0) lon += 360.0;
    while (lon > 180.0) lon -= 360.0;
    std::lock_guard<std::mutex> lock(mutex_);
    home_ = GeoPoint {lat, lon};
    home_grid_ = latLonToMaidenhead(lat, lon, 6);
    has_home_ = true;
    recomputeDistancesLocked();
}

std::string RadioMapStore::homeGrid() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return home_grid_;
}

GeoPoint RadioMapStore::homePoint() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return home_;
}

void RadioMapStore::recomputeDistancesLocked()
{
    if (!has_home_) {
        return;
    }
    for (auto& c : contacts_) {
        c.distance_km = greatCircleDistanceKm(home_.lat, home_.lon, c.lat, c.lon);
        c.bearing_deg = greatCircleBearingDeg(home_.lat, home_.lon, c.lat, c.lon);
    }
    for (auto& st : aprs_stations_) {
        st.distance_km = greatCircleDistanceKm(home_.lat, home_.lon, st.lat, st.lon);
        st.bearing_deg = greatCircleBearingDeg(home_.lat, home_.lon, st.lat, st.lon);
    }
}

bool RadioMapStore::ingestFt8(const decode::Ft8Message& msg, uint64_t freq_hz, uint64_t utc_ms)
{
    const std::string grid = toUpperTrim(msg.grid);
    double lat = 0.0, lon = 0.0;
    if (!maidenheadToLatLon(grid, &lat, &lon)) {
        return false;
    }
    const std::string call = toUpperTrim(msg.from);
    if (call.empty()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    MapContact c;
    c.id = next_id_++;
    c.utc_ms = utc_ms;
    c.mode = "FT8";
    c.freq_hz = freq_hz;
    c.callsign = call;
    c.grid = grid;
    c.dxcc_entity = lookupDxccEntity(call);
    c.lat = lat;
    c.lon = lon;
    c.snr_db = static_cast<double>(msg.db);
    c.summary = msg.text;
    if (has_home_) {
        c.distance_km = greatCircleDistanceKm(home_.lat, home_.lon, lat, lon);
        c.bearing_deg = greatCircleBearingDeg(home_.lat, home_.lon, lat, lon);
    }
    contacts_.push_back(std::move(c));
    constexpr size_t kMaxContacts = 500;
    if (contacts_.size() > kMaxContacts) {
        contacts_.erase(contacts_.begin(),
                        contacts_.begin() + static_cast<long>(contacts_.size() - kMaxContacts));
    }
    return true;
}

bool RadioMapStore::ingestWspr(const decode::WsprResult& res, uint64_t freq_hz, uint64_t utc_ms)
{
    const std::string grid = toUpperTrim(res.locator);
    double lat = 0.0, lon = 0.0;
    if (!maidenheadToLatLon(grid, &lat, &lon)) {
        return false;
    }
    const std::string call = toUpperTrim(res.callsign);
    if (call.empty()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    MapContact c;
    c.id = next_id_++;
    c.utc_ms = utc_ms;
    c.mode = "WSPR";
    c.freq_hz = freq_hz;
    c.callsign = call;
    c.grid = grid;
    c.dxcc_entity = lookupDxccEntity(call);
    c.lat = lat;
    c.lon = lon;
    c.snr_db = res.snr_est_db;
    c.power_dbm = res.power_dbm;
    c.summary = call + " " + grid + " " + std::to_string(res.power_dbm) + " dBm";
    if (has_home_) {
        c.distance_km = greatCircleDistanceKm(home_.lat, home_.lon, lat, lon);
        c.bearing_deg = greatCircleBearingDeg(home_.lat, home_.lon, lat, lon);
    }
    contacts_.push_back(std::move(c));
    constexpr size_t kMaxContacts = 500;
    if (contacts_.size() > kMaxContacts) {
        contacts_.erase(contacts_.begin(),
                        contacts_.begin() + static_cast<long>(contacts_.size() - kMaxContacts));
    }
    return true;
}

bool RadioMapStore::ingestAprs(const decode::AprsPacket& pkt, uint64_t freq_hz, uint64_t utc_ms)
{
    bool updated = false;
    std::lock_guard<std::mutex> lock(mutex_);

    if (pkt.has_message && !pkt.message.text.empty()) {
        MapAprsMessage m;
        m.utc_ms = utc_ms;
        m.from = pkt.message.from.empty() ? pkt.src : pkt.message.from;
        m.to = pkt.message.to;
        m.text = pkt.message.text;
        m.msg_id = pkt.message.msg_id;
        aprs_messages_.push_back(std::move(m));
        constexpr size_t kMaxMsgs = 200;
        if (aprs_messages_.size() > kMaxMsgs) {
            aprs_messages_.erase(aprs_messages_.begin(),
                                 aprs_messages_.begin() +
                                     static_cast<long>(aprs_messages_.size() - kMaxMsgs));
        }
        updated = true;
    }

    const decode::AprsPosition* pos = nullptr;
    std::string st_name = pkt.src;
    bool is_obj = false;
    if (pkt.has_object) {
        pos = &pkt.object.position;
        if (!pkt.object.name.empty()) {
            st_name = pkt.object.name;
        }
        is_obj = true;
    } else if (pkt.has_position) {
        pos = &pkt.position;
    }

    if (pos != nullptr && std::isfinite(pos->lat) && std::isfinite(pos->lon) &&
        std::fabs(pos->lat) <= 90.0 && std::fabs(pos->lon) <= 180.0) {
        auto it = std::find_if(aprs_stations_.begin(), aprs_stations_.end(),
                               [&](const MapAprsStation& s) { return s.callsign == st_name; });
        if (it == aprs_stations_.end()) {
            constexpr size_t kMaxStations = 256;
            if (aprs_stations_.size() >= kMaxStations) {
                aprs_stations_.erase(aprs_stations_.begin());
            }
            MapAprsStation st;
            st.callsign = st_name;
            st.owner = pkt.src;
            st.is_object = is_obj;
            aprs_stations_.push_back(std::move(st));
            it = std::prev(aprs_stations_.end());
        }
        it->lat = pos->lat;
        it->lon = pos->lon;
        it->grid = latLonToMaidenhead(pos->lat, pos->lon, 6);
        it->dxcc_entity = lookupDxccEntity(pkt.src);
        if (!pos->comment.empty()) {
            it->comment = pos->comment;
        } else if (pkt.has_status && !pkt.status_text.empty()) {
            it->comment = pkt.status_text;
        }
        it->last_seen_ms = utc_ms;
        it->packet_count += 1;
        if (has_home_) {
            it->distance_km = greatCircleDistanceKm(home_.lat, home_.lon, pos->lat, pos->lon);
            it->bearing_deg = greatCircleBearingDeg(home_.lat, home_.lon, pos->lat, pos->lon);
        }
        if (it->track.empty() ||
            greatCircleDistanceKm(it->track.back().lat, it->track.back().lon, pos->lat, pos->lon) >
                0.05) {
            it->track.push_back(GeoPoint {pos->lat, pos->lon});
            constexpr size_t kMaxTrack = 64;
            if (it->track.size() > kMaxTrack) {
                it->track.erase(it->track.begin());
            }
        }
        if (pos->has_weather) {
            const auto& w = pos->weather;
            it->weather.valid = true;
            if (w.has_temp_f) {
                it->weather.has_temp_c = true;
                it->weather.temp_c = (static_cast<double>(w.temp_f) - 32.0) * (5.0 / 9.0);
            }
            if (w.has_humidity) {
                it->weather.has_humidity = true;
                it->weather.humidity = w.humidity;
            }
            if (w.has_pressure_hpa) {
                it->weather.has_pressure_hpa = true;
                it->weather.pressure_hpa = w.pressure_hpa;
            }
            if (w.has_gust_mph) {
                it->weather.has_wind_gust_kmh = true;
                it->weather.wind_gust_kmh = static_cast<double>(w.gust_mph) * 1.60934;
            }
            if (w.has_rain_24h) {
                it->weather.has_rain_24h_mm = true;
                // APRS rain is in hundredths of an inch.
                it->weather.rain_24h_mm = static_cast<double>(w.rain_24h) * 0.254;
            }
        }

        // Also record as a unified map contact entry for quick inspection.
        MapContact c;
        c.id = next_id_++;
        c.utc_ms = utc_ms;
        c.mode = "APRS";
        c.freq_hz = freq_hz;
        c.callsign = st_name;
        c.grid = it->grid;
        c.dxcc_entity = it->dxcc_entity;
        c.lat = pos->lat;
        c.lon = pos->lon;
        c.distance_km = it->distance_km;
        c.bearing_deg = it->bearing_deg;
        c.summary = it->comment.empty() ? pkt.info : it->comment;
        contacts_.push_back(std::move(c));
        constexpr size_t kMaxContacts = 500;
        if (contacts_.size() > kMaxContacts) {
            contacts_.erase(contacts_.begin(),
                            contacts_.begin() + static_cast<long>(contacts_.size() - kMaxContacts));
        }
        updated = true;
    }

    return updated;
}

void RadioMapStore::clear()
{
    std::lock_guard<std::mutex> lock(mutex_);
    contacts_.clear();
    aprs_stations_.clear();
    aprs_messages_.clear();
}

RadioMapSnapshot RadioMapStore::snapshot() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    RadioMapSnapshot snap;
    snap.home_grid = home_grid_;
    snap.home = home_;
    snap.has_home = has_home_;
    snap.contacts = contacts_;
    snap.aprs_stations = aprs_stations_;
    snap.aprs_messages = aprs_messages_;
    return snap;
}

} // namespace tefconsole::engine
