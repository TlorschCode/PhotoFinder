#include <infrastructure/database/database.h>
#include <infrastructure/models./model_runtime.h>
#include <filesystem>
#include <windows.h>

namespace fs = std::filesystem;


struct FileTimestamps {
    uint32 createdMins = 0;
    uint32 modifiedMins = 0;
};


uint32_t filetimeToMins(const FILETIME& ft) {
    ULARGE_INTEGER ull;
    ull.LowPart = ft.dwLowDateTime;
    ull.HighPart = ft.dwHighDateTime;

    // 1. Convert 100-ns intervals to seconds
    // 2. Subtract seconds between Jan 1, 1601 and Jan 1, 1970
    uint64_t unix_seconds = (ull.QuadPart / 10000000ULL) - 11644473600ULL;

    // 3. Convert seconds to minutes
    return static_cast<uint32_t>(unix_seconds / 60ULL);
}


FileTimestamps getFileTimestamps(const std::filesystem::path& path) {
    WIN32_FILE_ATTRIBUTE_DATA fileInfo;
    
    // GetFileAttributesExW natively accepts path.c_str() (wchar_t*) on Windows
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fileInfo)) {
        return {
            filetimeToMins(fileInfo.ftCreationTime),
            filetimeToMins(fileInfo.ftLastWriteTime)
        };
    }

    return {0, 0}; // File not found or access denied
}


static std::string getFormatFromPath(std::string_view path) {
    size_t pos = path.find_last_of('.');
    if (pos != std::string::npos) {
        return std::string(path.substr(pos + 1));
    }
    return "";
}

ImageInfo getImageInfoFromPath(const std::string& path) {
    ImageInfo imageInfo{};
    imageInfo.path = path;
    imageInfo.format = getFormatFromPath(path);
    imageInfo.fileSize = fs::file_size(path);

    cv::Mat img = cv::imread(path, cv::IMREAD_UNCHANGED);
    if (img.empty()) {
        return ImageInfo{};
    }

    imageInfo.height = img.cols;
    imageInfo.width = img.rows;

    FileTimestamps timestamps = getFileTimestamps(path);
    imageInfo.modifiedTime = timestamps.modifiedMins;
    imageInfo.createdTime = timestamps.createdMins;

    // TODO: IMELEMENT imageInfo construction
    imageInfo.imageEmbedding;
    imageInfo.imageHash;
    imageInfo.textEmbedding;
    imageInfo.textHash;
    
    return std::move(imageInfo);
}


int main() {
    DatabaseManager db{};
    
    Models models{};

    // try {
    //     db.openDB(R"(C:\Users\thoma\VS-Code Programs\REAL PROJECTS\PhotoFinderBackend\data\images.db)");
    // } catch (const std::exception& e) {
    //     std::cout << "Error: " << e.what() << std::endl;
    //     return 1;
    // }

    // try {
    //     db.insert()
    // } catch (const std::exception& e) {
    //     std::cout << "Error: " << e.what() << std::endl;
    //     return 1;
    // }
    
    return 0;
}
