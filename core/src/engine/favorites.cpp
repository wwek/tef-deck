#include "tefconsole/engine/favorites.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <fstream>

namespace tefconsole::engine {
namespace {

uint64_t nowEpochMs()
{
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch())
            .count());
}

std::string trimText(const std::string& value)
{
    size_t b = 0;
    while (b < value.size() && std::isspace(static_cast<unsigned char>(value[b]))) {
        ++b;
    }
    size_t e = value.size();
    while (e > b && std::isspace(static_cast<unsigned char>(value[e - 1]))) {
        --e;
    }
    return value.substr(b, e - b);
}

std::string lowerText(std::string value)
{
    for (char& c : value) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return value;
}

std::string demodToAtom(protocol::Demod demod)
{
    return protocol::demodAtom(demod);
}

bool parseDemodAtom(const std::string& atom, protocol::Demod* out)
{
    return protocol::parseDemod(atom, out);
}

} // namespace

FavoritesStore::FavoritesStore()
{
    items_.clear();
    categories_.clear();
    id_seq_ = 0;
}

std::string FavoritesStore::nextId(const char* prefix)
{
    ++id_seq_;
    return std::string(prefix) + std::to_string(nowEpochMs()) + "_" +
           std::to_string(id_seq_);
}

std::string FavoritesStore::categoryName(const std::string& id) const
{
    if (id == "broadcast") {
        return "Broadcast";
    }
    if (id == "ham") {
        return "HAM";
    }
    for (const FavoriteCategory& category : categories_) {
        if (category.id == id) {
            return category.name;
        }
    }
    return id.empty() ? "HAM" : id;
}

void FavoritesStore::ensureCategory(const std::string& id)
{
    if (id == "broadcast" || id == "ham") {
        return;
    }
    for (const FavoriteCategory& category : categories_) {
        if (category.id == id) {
            return;
        }
    }
    FavoriteCategory category;
    category.id = id;
    category.name = id.substr(0, 24);
    categories_.push_back(category);
}

void FavoritesStore::normalizeItem(FavoriteItem* item)
{
    item->category = trimText(item->category);
    if (item->category.empty()) {
        item->category = "ham";
    }
    if (item->category == "Broadcast") {
        item->category = "broadcast";
    }
    item->name = trimText(item->name);
    if (item->name.empty() && item->freq_khz > 0) {
        char buf[64];
        if (item->freq_khz >= 1000) {
            std::snprintf(buf, sizeof(buf), "%s %.3f MHz", protocol::demodName(item->demod),
                          static_cast<double>(item->freq_khz) / 1000.0);
        } else {
            std::snprintf(buf, sizeof(buf), "%s %u kHz", protocol::demodName(item->demod),
                          item->freq_khz);
        }
        item->name = buf;
    }
    item->bandwidth = std::max(0, item->bandwidth);
    item->fine_10hz = std::clamp(item->fine_10hz, 0, 99);
    item->narrow_pitch_hz = std::clamp(item->narrow_pitch_hz, 200, 5000);
    item->note = trimText(item->note);
    item->tags = trimText(item->tags);
    if (item->created_at_ms == 0) {
        item->created_at_ms = nowEpochMs();
    }
    ensureCategory(item->category);
}

bool FavoritesStore::addCategory(const std::string& raw_name, std::string* out_id)
{
    const std::string name = trimText(raw_name).substr(0, 24);
    if (name.empty()) {
        return false;
    }
    const std::string lower = lowerText(name);
    if (lower == "broadcast" || lower == "ham") {
        if (out_id != nullptr) {
            *out_id = lower;
        }
        return true;
    }
    for (const FavoriteCategory& category : categories_) {
        if (lowerText(category.name) == lower || lowerText(category.id) == lower) {
            if (out_id != nullptr) {
                *out_id = category.id;
            }
            return true;
        }
    }
    FavoriteCategory category;
    category.id = nextId("cat_");
    category.name = name;
    categories_.push_back(category);
    if (out_id != nullptr) {
        *out_id = category.id;
    }
    return true;
}

bool FavoritesStore::renameCategory(const std::string& raw_id, const std::string& raw_name)
{
    const std::string id = trimText(raw_id);
    const std::string name = trimText(raw_name).substr(0, 24);
    if (id.empty() || name.empty() || id == "broadcast" || id == "ham") {
        return false;
    }
    const std::string lower = lowerText(name);
    for (const FavoriteCategory& category : categories_) {
        if (category.id != id && lowerText(category.name) == lower) {
            return false;
        }
    }
    for (FavoriteCategory& category : categories_) {
        if (category.id == id) {
            category.name = name;
            return true;
        }
    }
    return false;
}

bool FavoritesStore::deleteCategory(const std::string& raw_id)
{
    const std::string id = trimText(raw_id);
    if (id.empty() || id == "broadcast" || id == "ham") {
        return false;
    }
    for (size_t i = 0; i < categories_.size(); ++i) {
        if (categories_[i].id == id) {
            categories_.erase(categories_.begin() + static_cast<long>(i));
            for (FavoriteItem& item : items_) {
                if (item.category == id) {
                    item.category = "ham";
                }
            }
            return true;
        }
    }
    return false;
}

bool FavoritesStore::addItem(FavoriteItem item)
{
    normalizeItem(&item);
    if (item.freq_khz == 0 && item.name.empty()) {
        return false;
    }
    if (item.id.empty()) {
        item.id = nextId("fav_");
    }
    for (const FavoriteItem& existing : items_) {
        if (existing.id == item.id) {
            return false;
        }
    }
    items_.push_back(item);
    return true;
}

bool FavoritesStore::updateItem(const FavoriteItem& raw_item)
{
    FavoriteItem item = raw_item;
    normalizeItem(&item);
    for (FavoriteItem& existing : items_) {
        if (existing.id == item.id) {
            existing = item;
            return true;
        }
    }
    return false;
}

bool FavoritesStore::removeItem(const std::string& id)
{
    for (size_t i = 0; i < items_.size(); ++i) {
        if (items_[i].id == id) {
            items_.erase(items_.begin() + static_cast<long>(i));
            return true;
        }
    }
    return false;
}

FavoriteItem* FavoritesStore::findItem(const std::string& id)
{
    for (FavoriteItem& item : items_) {
        if (item.id == id) {
            return &item;
        }
    }
    return nullptr;
}

bool FavoritesStore::load(const std::string& path)
{
    items_.clear();
    categories_.clear();
    id_seq_ = 0;
    std::ifstream in(path);
    if (!in) {
        return false;
    }
    try {
        nlohmann::json root;
        in >> root;
        if (!root.is_object()) {
            return false;
        }
        if (root.contains("categories") && root["categories"].is_array()) {
            for (const auto& entry : root["categories"]) {
                if (!entry.is_object()) {
                    continue;
                }
                FavoriteCategory category;
                category.id = trimText(entry.value("id", std::string()));
                category.name = trimText(entry.value("name", std::string())).substr(0, 24);
                if (category.id.empty() || category.id == "broadcast" ||
                    category.id == "ham") {
                    continue;
                }
                if (category.name.empty()) {
                    category.name = category.id.substr(0, 24);
                }
                categories_.push_back(category);
            }
        }
        if (root.contains("items") && root["items"].is_array()) {
            for (const auto& entry : root["items"]) {
                if (!entry.is_object()) {
                    continue;
                }
                FavoriteItem item;
                item.id = trimText(entry.value("id", std::string()));
                item.category = entry.value("category", std::string("ham"));
                item.name = entry.value("name", std::string());
                const long long freq = entry.value("freq_khz", 0LL);
                item.freq_khz =
                    static_cast<uint32_t>(std::clamp<long long>(freq, 0, 327100));
                protocol::Demod demod = protocol::Demod::WFM;
                if (parseDemodAtom(entry.value("demod", std::string("wfm")), &demod)) {
                    item.demod = demod;
                }
                item.bandwidth = entry.value("bandwidth", 0);
                item.fine_10hz = entry.value("fine_10hz", 0);
                item.narrow_pitch_hz = entry.value("narrow_pitch_hz", 700);
                item.note = entry.value("note", std::string());
                item.tags = entry.value("tags", std::string());
                const long long created = entry.value("created_at_ms", 0LL);
                item.created_at_ms =
                    created > 0 ? static_cast<uint64_t>(created) : 0;
                normalizeItem(&item);
                if (item.id.empty()) {
                    item.id = nextId("fav_");
                }
                if (item.freq_khz == 0 && item.name.empty()) {
                    continue;
                }
                items_.push_back(item);
            }
        }
    } catch (...) {
        items_.clear();
        categories_.clear();
        return false;
    }
    return true;
}

bool FavoritesStore::save(const std::string& path) const
{
    nlohmann::json root;
    root["version"] = 1;
    nlohmann::json cats = nlohmann::json::array();
    for (const FavoriteCategory& category : categories_) {
        cats.push_back({{"id", category.id}, {"name", category.name}});
    }
    root["categories"] = cats;
    nlohmann::json arr = nlohmann::json::array();
    for (const FavoriteItem& item : items_) {
        arr.push_back({
            {"id", item.id},
            {"category", item.category},
            {"name", item.name},
            {"freq_khz", item.freq_khz},
            {"demod", demodToAtom(item.demod)},
            {"bandwidth", item.bandwidth},
            {"fine_10hz", item.fine_10hz},
            {"narrow_pitch_hz", item.narrow_pitch_hz},
            {"note", item.note},
            {"tags", item.tags},
            {"created_at_ms", item.created_at_ms},
        });
    }
    root["items"] = arr;
    std::ofstream out(path, std::ios::trunc);
    if (!out) {
        return false;
    }
    out << root.dump(2) << "\n";
    return static_cast<bool>(out);
}

} // namespace tefconsole::engine
