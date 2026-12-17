
#pragma once

#include <sqlite3/sqlite3.h>

#include <string>
#include <string_view>
#include <vector>

#include <lib/image_info.h>

inline constexpr std::string_view CREATE_DEFAULT_TABLE = R"(
    CREATE TABLE IF NOT EXISTS images (
        id INTEGER PRIMARY KEY,
        path TEXT UNIQUE NOT NULL,
        width INTEGER NOT NULL,
        height INTEGER NOT NULL,
        file_size INTEGER NOT NULL,
        format TEXT NOT NULL,
        image_embedding BLOB NOT NULL,
        image_hash INTEGER NOT NULL,
        text_embedding BLOB NOT NULL,
        text TEXT NOT NULL,
        date_created INTEGER NOT NULL,
        date_modified INTEGER NOT NULL
    );
)";

class DatabaseManager {
private:
    sqlite3* db = nullptr;

public:
    DatabaseManager() = default;

    DatabaseManager(const DatabaseManager&) = delete;
    DatabaseManager& operator=(const DatabaseManager&) = delete;

    DatabaseManager(DatabaseManager&& other) noexcept;
    DatabaseManager& operator=(DatabaseManager&& other) noexcept;

    ~DatabaseManager();

    void openDB(const std::string& path);

    void insert(const ImageInfo& imageInfo);

    void deleteEntry(const std::string& path);

    // Searches the images table using a SQL WHERE condition.
    // Pass the condition WITHOUT the WHERE keyword.
    //
    // An empty condition returns every image.
    //
    // Example:
    // runSQLSearch("width > 1000 AND format = 'JPEG'")
    [[nodiscard]] std::vector<ImageInfo> select(
        const std::string& whereClause
    ) const;
};
