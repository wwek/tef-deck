#pragma once

#include "tefconsole/decode/decoder.h"

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace tefconsole::engine {

struct GeoPoint {
    double lat = 0.0; // degrees [-90, +90]
    double lon = 0.0; // degrees [-180, +180]
};

// Pure natural geographic coastline polygon/polyline (NO political borders).
struct CoastlineFeature {
    const char* id = "";
    bool closed = true;
    const GeoPoint* points = nullptr;
    size_t count = 0;
};

struct SolarTerminator {
    double subsolar_lat = 0.0;
    double subsolar_lon = 0.0;
    std::vector<GeoPoint> curve; // sorted lon from -180 to +180
};

struct MapContact {
    uint64_t id = 0;
    uint64_t utc_ms = 0;
    std::string mode;        // "FT8", "WSPR", "APRS"
    uint64_t freq_hz = 0;
    std::string callsign;
    std::string grid;        // 4 or 6 char Maidenhead locator
    std::string dxcc_entity; // Amateur radio DXCC Entity / Region
    double lat = 0.0;
    double lon = 0.0;
    double distance_km = 0.0;
    double bearing_deg = 0.0;
    double snr_db = 0.0;
    int power_dbm = 0;
    std::string summary;
};

struct MapAprsWeather {
    bool valid = false;
    bool has_temp_c = false;
    double temp_c = 0.0;
    bool has_humidity = false;
    int humidity = 0;
    bool has_pressure_hpa = false;
    double pressure_hpa = 0.0;
    bool has_wind_gust_kmh = false;
    double wind_gust_kmh = 0.0;
    bool has_rain_24h_mm = false;
    double rain_24h_mm = 0.0;
};

struct MapAprsStation {
    std::string callsign;
    std::string owner;
    bool is_object = false;
    double lat = 0.0;
    double lon = 0.0;
    double distance_km = 0.0;
    double bearing_deg = 0.0;
    std::string grid;
    std::string dxcc_entity;
    std::string comment;
    uint64_t last_seen_ms = 0;
    int packet_count = 0;
    MapAprsWeather weather;
    std::vector<GeoPoint> track; // bounded chronological trail (up to 64 points)
};

struct MapAprsMessage {
    uint64_t utc_ms = 0;
    std::string from;
    std::string to;
    std::string text;
    std::string msg_id;
};

struct RadioMapSnapshot {
    std::string home_grid;
    GeoPoint home;
    bool has_home = false;
    std::vector<MapContact> contacts;
    std::vector<MapAprsStation> aprs_stations;
    std::vector<MapAprsMessage> aprs_messages;
};

// Natural geographic coastlines only (continents + major islands including
// Mainland China, Taiwan Island, Hainan Island; zero political borders).
const std::vector<CoastlineFeature>& naturalCoastlines();

// Validate and convert 4- or 6-character Maidenhead grid locator to center lat/lon.
bool isValidMaidenhead(const std::string& grid);
bool maidenheadToLatLon(const std::string& grid, double* out_lat, double* out_lon);
std::string latLonToMaidenhead(double lat, double lon, int precision = 6);

// Great-circle distance (km, WGS84 mean radius 6371.0 km) and initial bearing [0, 360).
double greatCircleDistanceKm(double lat1, double lon1, double lat2, double lon2);
double greatCircleBearingDeg(double lat1, double lon1, double lat2, double lon2);

// Sample a great-circle arc split into continuous polyline segments across the antimeridian.
std::vector<std::vector<GeoPoint>> sampleGreatCirclePath(double lat1, double lon1,
                                                         double lat2, double lon2,
                                                         int segments = 32);

// Compute real-time solar terminator (Grayline) for a UTC Unix timestamp in seconds.
SolarTerminator computeSolarTerminator(int64_t utc_epoch_sec, int lon_steps = 72);

// Thread-safe offline store for FT8 / WSPR / APRS contacts, station trails, and weather.
class RadioMapStore {
public:
    RadioMapStore();

    bool setHomeGrid(const std::string& grid);
    void setHomeLatLon(double lat, double lon);
    std::string homeGrid() const;
    GeoPoint homePoint() const;

    bool ingestFt8(const decode::Ft8Message& msg, uint64_t freq_hz, uint64_t utc_ms);
    bool ingestWspr(const decode::WsprResult& res, uint64_t freq_hz, uint64_t utc_ms);
    bool ingestAprs(const decode::AprsPacket& pkt, uint64_t freq_hz, uint64_t utc_ms);

    // Clear all contacts, APRS stations, and APRS messages while keeping home QTH.
    void clear();

    RadioMapSnapshot snapshot() const;

private:
    void recomputeDistancesLocked();

    mutable std::mutex mutex_;
    std::string home_grid_ = "OM91";
    GeoPoint home_ {31.5, 119.0};
    bool has_home_ = true;
    uint64_t next_id_ = 1;
    std::vector<MapContact> contacts_;
    std::vector<MapAprsStation> aprs_stations_;
    std::vector<MapAprsMessage> aprs_messages_;
};

} // namespace tefconsole::engine
