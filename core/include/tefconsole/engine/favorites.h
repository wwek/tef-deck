#pragma once

#include "tefconsole/protocol/protocol.h"

#include <cstdint>
#include <string>
#include <vector>

namespace tefconsole::engine {

struct FavoriteCategory {
    std::string id;
    std::string name;
};

struct FavoriteItem {
    std::string id;
    std::string category = "ham";
    std::string name;
    uint32_t freq_khz = 0;
    protocol::Demod demod = protocol::Demod::WFM;
    int bandwidth = 0;
    int fine_10hz = 0;
    int narrow_pitch_hz = 700;
    std::string note;
    std::string tags;
    uint64_t created_at_ms = 0;
};

// Frequency bookmark store with categories and local JSON persistence.
// Built-in category "broadcast" always exists; "ham" is the default fallback.
class FavoritesStore {
public:
    FavoritesStore();

    const std::vector<FavoriteItem>& items() const { return items_; }
    const std::vector<FavoriteCategory>& categories() const { return categories_; }
    std::string categoryName(const std::string& id) const;

    // Returns true and fills out_id; duplicate names return the existing id.
    bool addCategory(const std::string& name, std::string* out_id = nullptr);
    bool renameCategory(const std::string& id, const std::string& name);
    // Deletes a custom category and moves its items to "ham".
    bool deleteCategory(const std::string& id);

    bool addItem(FavoriteItem item);
    bool updateItem(const FavoriteItem& item);
    bool removeItem(const std::string& id);
    FavoriteItem* findItem(const std::string& id);

    bool load(const std::string& path);
    bool save(const std::string& path) const;

private:
    std::string nextId(const char* prefix);
    void normalizeItem(FavoriteItem* item);
    void ensureCategory(const std::string& id);

    std::vector<FavoriteItem> items_;
    std::vector<FavoriteCategory> categories_;
    uint64_t id_seq_ = 0;
};

} // namespace tefconsole::engine
