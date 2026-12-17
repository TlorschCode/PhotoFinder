#pragma once

#include <lib/image_info.h>
#include <infrastructure/models/model_runtime.h>
#include <lib/search_query.h>
#include <string_view>
#include <vector>

class SearchService {
public:
    SearchService();

    SearchQuery parseStringToQuery(std::string query, Models& models);

    // Get all images in given vector that contain a substring `query`
    [[nodiscard]] std::vector<const ImageInfo*> getImagesWithText(const std::vector<ImageInfo>& vec, std::string_view query);

    // Search all images in a given vector by `SearchQuery query`, returning results sorted by relevance
    [[nodiscard]] std::vector<ImageInfo> searchImages(const std::vector<ImageInfo>& vec, const SearchQuery& query);
};

