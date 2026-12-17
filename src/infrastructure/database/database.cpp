
#include "database.h"

#include <sqlite3/sqlite3.h>

#include <cstring>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>
#include <algorithm>
#include <cctype>

std::string normalizePath(std::string path) {
    std::transform(path.begin(), path.end(), path.begin(), [](unsigned char c) {
        if (c == '\\') {
            return '/';
        }
        return static_cast<char>(std::tolower(c));
    });
    return path;
}

std::string getNormalizedPath(const std::string& path) {
    std::string result(path.size(), '\0');
    std::transform(path.begin(), path.end(), result.begin(), [](unsigned char c) {
        if (c == '\\') {
            return '/';
        }
        return static_cast<char>(std::tolower(c));
    });
    return result;
}

namespace {

std::string normalizePath(std::string path) {
    std::transform(path.begin(), path.end(), path.begin(), [](unsigned char c) {
        if (c == '\\') {
            return '/';
        }
        return static_cast<char>(std::tolower(c));
    });
    return path;
}

// Automatically finalize SQLite statements.
using StatementPtr = std::unique_ptr<
    sqlite3_stmt,
    decltype(&sqlite3_finalize)
>;

StatementPtr prepareStatement(sqlite3* db, const char* sql) {
    sqlite3_stmt* rawStatement = nullptr;

    const int rc = sqlite3_prepare_v2(
        db,
        sql,
        -1,
        &rawStatement,
        nullptr
    );

    if (rc != SQLITE_OK) {
        if (rawStatement) {
            sqlite3_finalize(rawStatement);
        }

        throw std::runtime_error(
            "Failed to prepare SQL statement: " +
            std::string(sqlite3_errmsg(db))
        );
    }

    return StatementPtr(rawStatement, sqlite3_finalize);
}

void checkBindResult(sqlite3* db, int rc) {
    if (rc != SQLITE_OK) {
        throw std::runtime_error(
            "SQLite bind failed: " +
            std::string(sqlite3_errmsg(db))
        );
    }
}

// Bind a container as a SQLite BLOB.
template <typename Container>
void bindBlob(
    sqlite3* db,
    sqlite3_stmt* stmt,
    int index,
    const Container& container
) {
    const auto byteCount = container.size() *
        sizeof(*container.data());

    if (byteCount > static_cast<std::size_t>(
            std::numeric_limits<int>::max())) {
        throw std::runtime_error("BLOB is too large for SQLite");
    }

    checkBindResult(
        db,
        sqlite3_bind_blob(
            stmt,
            index,
            container.data(),
            static_cast<int>(byteCount),
            SQLITE_TRANSIENT
        )
    );
}

// Read a SQLite BLOB into an existing container.
// The stored BLOB must have exactly the expected size.
template <typename Container>
void readBlob(
    sqlite3_stmt* stmt,
    int column,
    Container& destination
) {
    using Element = std::remove_cv_t<
        std::remove_reference_t<
            decltype(*destination.data())
        >
    >;

    static_assert(
        std::is_trivially_copyable_v<Element>,
        "BLOB elements must be trivially copyable"
    );

    const int byteCount = sqlite3_column_bytes(stmt, column);

    const std::size_t expectedSize =
        destination.size() * sizeof(Element);

    if (byteCount < 0 ||
        static_cast<std::size_t>(byteCount) != expectedSize) {
        throw std::runtime_error(
            "Database BLOB size does not match ImageInfo"
        );
    }

    const void* blob = sqlite3_column_blob(stmt, column);

    if (expectedSize > 0 && blob == nullptr) {
        throw std::runtime_error(
            "Failed to read BLOB from database"
        );
    }

    if (expectedSize > 0) {
        std::memcpy(
            destination.data(),
            blob,
            expectedSize
        );
    }
}

// Safely retrieve a SQLite TEXT column.
std::string readText(sqlite3_stmt* stmt, int column) {
    const auto* text = sqlite3_column_text(stmt, column);

    if (!text) {
        return {};
    }

    const int length = sqlite3_column_bytes(stmt, column);

    return std::string(
        reinterpret_cast<const char*>(text),
        static_cast<std::size_t>(length)
    );
}

// Skip whitespace when checking the remainder of a prepared query.
const char* skipWhitespace(const char* text) {
    while (*text == ' ' ||
           *text == '\t' ||
           *text == '\n' ||
           *text == '\r') {
        ++text;
    }

    return text;
}

} // namespace


// ------------------------------------------------------------
// Construction / destruction
// ------------------------------------------------------------

DatabaseManager::DatabaseManager(DatabaseManager&& other) noexcept
    : db(std::exchange(other.db, nullptr)) {
}

DatabaseManager& DatabaseManager::operator=(
    DatabaseManager&& other
) noexcept {
    if (this != &other) {
        if (db) {
            sqlite3_close_v2(db);
        }

        db = std::exchange(other.db, nullptr);
    }

    return *this;
}

DatabaseManager::~DatabaseManager() {
    if (db) {
        sqlite3_close_v2(db);
    }
}


// ------------------------------------------------------------
// Database initialization
// ------------------------------------------------------------

void DatabaseManager::openDB(const std::string& path) {
    if (db) {
        sqlite3_close_v2(db);
        db = nullptr;
    }

    const int rc = sqlite3_open(path.c_str(), &db);

    if (rc != SQLITE_OK) {
        const std::string error = db
            ? sqlite3_errmsg(db)
            : "Out of memory";

        if (db) {
            sqlite3_close_v2(db);
            db = nullptr;
        }

        throw std::runtime_error(
            "Failed to open database: " + error
        );
    }

    char* errorMessage = nullptr;

    const int schemaResult = sqlite3_exec(
        db,
        CREATE_DEFAULT_TABLE.data(),
        nullptr,
        nullptr,
        &errorMessage
    );

    if (schemaResult != SQLITE_OK) {
        const std::string error = errorMessage
            ? errorMessage
            : sqlite3_errmsg(db);

        sqlite3_free(errorMessage);

        throw std::runtime_error(
            "Failed to create database schema: " + error
        );
    }
}


// ------------------------------------------------------------
// Insert
// ------------------------------------------------------------

void DatabaseManager::insert(const ImageInfo& imageInfo) {
    if (!db) {
        throw std::runtime_error(
            "Cannot insert into unopened database"
        );
    }

    constexpr const char* sql = R"(
        INSERT OR REPLACE INTO images (
            path,
            width,
            height,
            file_size,
            format,
            image_embedding,
            image_hash,
            text_embedding,
            text,
            date_created,
            date_modified
        )
        VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);
    )";

    std::string normPath = getNormalizedPath(imageInfo.path);

    auto stmt = prepareStatement(db, sql);

    checkBindResult(db, sqlite3_bind_text(
        stmt.get(),
        1,
        normPath.c_str(),
        -1,
        SQLITE_TRANSIENT
    ));

    checkBindResult(db, sqlite3_bind_int64(
        stmt.get(), 2, imageInfo.width
    ));

    checkBindResult(db, sqlite3_bind_int64(
        stmt.get(), 3, imageInfo.height
    ));

    checkBindResult(db, sqlite3_bind_int64(
        stmt.get(), 4, imageInfo.fileSize
    ));

    checkBindResult(db, sqlite3_bind_text(
        stmt.get(),
        5,
        imageInfo.format.c_str(),
        -1,
        SQLITE_TRANSIENT
    ));

    

    bindBlob(db, stmt.get(), 6, imageInfo.imageEmbedding);
    checkBindResult(db, sqlite3_bind_int64(
        stmt.get(), 7, imageInfo.imageHash
    ));
    bindBlob(db, stmt.get(), 8, imageInfo.textEmbedding);
    checkBindResult(db, sqlite3_bind_text(
        stmt.get(),
        9,
        imageInfo.text.c_str(),
        -1,
        SQLITE_TRANSIENT
    ));

    checkBindResult(db, sqlite3_bind_int64(
        stmt.get(), 10, imageInfo.createdTime
    ));

    checkBindResult(db, sqlite3_bind_int64(
        stmt.get(), 11, imageInfo.modifiedTime
    ));

    const int rc = sqlite3_step(stmt.get());

    if (rc != SQLITE_DONE) {
        throw std::runtime_error(
            "Insert failed: " +
            std::string(sqlite3_errmsg(db))
        );
    }
}


// ------------------------------------------------------------
// SQL Search
// ------------------------------------------------------------

std::vector<ImageInfo> DatabaseManager::select(
    const std::string& whereClause
) const {
    if (!db) {
        throw std::runtime_error(
            "Cannot search unopened database"
        );
    }

    // SQLite SQL strings cannot contain embedded null bytes
    // when passed through the null-terminated prepare interface.
    if (whereClause.find('\0') != std::string::npos) {
        throw std::invalid_argument(
            "WHERE condition contains a null byte"
        );
    }

    // build the query
    std::string sql = R"(
        SELECT
            path,
            width,
            height,
            file_size,
            format,
            image_embedding,
            image_hash,
            text_embedding,
            text,
            date_created,
            date_modified
        FROM images
    )";

    if (!whereClause.empty()) {
        sql += " WHERE ";
        sql += whereClause;
    }

    sql += ";";

    // Prepare the statement.
    sqlite3_stmt* rawStatement = nullptr;
    const char* remainingSQL = nullptr;

    const int prepareResult = sqlite3_prepare_v2(
        db,
        sql.c_str(),
        -1,
        &rawStatement,
        &remainingSQL
    );

    StatementPtr stmt(rawStatement, sqlite3_finalize);

    if (prepareResult != SQLITE_OK) {
        throw std::runtime_error(
            "Search preparation failed: " +
            std::string(sqlite3_errmsg(db))
        );
    }

    // Ensure that the condition did not append another SQL statement.
    if (remainingSQL && *skipWhitespace(remainingSQL) != '\0') {
        throw std::invalid_argument(
            "Multiple SQL statements are not allowed"
        );
    }

    std::vector<ImageInfo> results;

    // Retrieve matching rows.
    while (true) {
        const int rc = sqlite3_step(stmt.get());

        if (rc == SQLITE_DONE) {
            break;
        }

        if (rc != SQLITE_ROW) {
            throw std::runtime_error(
                "Search execution failed: " +
                std::string(sqlite3_errmsg(db))
            );
        }

        ImageInfo imageInfo{};

        // Metadata
        imageInfo.path = readText(stmt.get(), 0);
        imageInfo.width = sqlite3_column_int64(stmt.get(), 1);
        imageInfo.height = sqlite3_column_int64(stmt.get(), 2);
        imageInfo.fileSize = sqlite3_column_int64(stmt.get(), 3);
        imageInfo.format = readText(stmt.get(), 4);

        // Binary data
        readBlob(stmt.get(), 5, imageInfo.imageEmbedding);
        imageInfo.imageHash = imageInfo.createdTime = sqlite3_column_int64(stmt.get(), 6);
        readBlob(stmt.get(), 7, imageInfo.textEmbedding);
        imageInfo.text = readText(stmt.get(), 8);

        // Timestamps
        imageInfo.createdTime = sqlite3_column_int64(stmt.get(), 9);
        imageInfo.modifiedTime = sqlite3_column_int64(stmt.get(), 10);

        results.push_back(std::move(imageInfo));
    }

    return results;
}

void DatabaseManager::deleteEntry(const std::string& path) {
    if (!db) {
        throw std::runtime_error(
            "Cannot delete from unopened database"
        );
    }

    std::string normPath = getNormalizedPath(path);

    constexpr const char* sql = "DELETE FROM images WHERE path = ?;";

    auto stmt = prepareStatement(db, sql);

    checkBindResult(db, sqlite3_bind_text64(
        stmt.get(),
        1,
        normPath.data(),
        static_cast<sqlite3_uint64>(normPath.size()),
        SQLITE_TRANSIENT,
        SQLITE_UTF8
    ));

    const int rc = sqlite3_step(stmt.get());

    if (rc != SQLITE_DONE) {
        throw std::runtime_error(
            "Delete failed: " +
            std::string(sqlite3_errmsg(db))
        );
    }
}
