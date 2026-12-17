#include "search_service.h"
#include "infrastructure/models/siglip_model.h"
#include "lib/search_query.h"
#include <filesystem>
#include <algorithm>
#include <cstdint>
#include <execution>
#include <functional>
#include <sstream>
#include <string>

/*
image semantic
text semantic
text exact
image exact (path)
*/

static constexpr inline bool wasNotFound(std::string::size_type result) { return result == std::string::npos; }
static constexpr inline bool wasFound(std::string::size_type result) { return result != std::string::npos; }

/*
TODO: Implement overload with attention mask and `SearchQuery oldQuery` overloads to
TODO: signal which queries should be computed so that sorting in real time can be
TODO: possible and parseStringToQuery doesn't have to run previously computed values
TODO: through the models for no reason
*/

[[nodiscard]] SearchQuery SearchService::parseStringToQuery(std::string strQuery, Models& models) {
    namespace fs = std::filesystem;
    constexpr char PARSE_NULL[6] = " \t\r\n\0";
    SearchQuery result{};
    std::stringstream stream(strQuery);

    std::string imageQuery, textQuery, textExact, imagePath, imageExactFlag;
    std::getline(stream, imageQuery, '|');
    std::getline(stream, textQuery, '|');
    std::getline(stream, textExact, '|');
    std::getline(stream, imagePath, '|');
    std::getline(stream, imageExactFlag, '|');

    auto isSet = [&](const std::string& s) {
        return wasFound(s.find_first_not_of(PARSE_NULL));
    };

    const bool hasImageQuery = isSet(imageQuery);
    const bool hasTextQuery  = isSet(textQuery);
    const bool hasTextExact  = isSet(textExact);
    const bool hasImagePath  = isSet(imagePath);
    const bool wantsHash     = wasFound(imageExactFlag.find("true"));
    const bool wantsSemantic = wasFound(imageExactFlag.find("false"));

    // Let a text embedding run in the background while the image file is processed
    const bool overlap = (hasImageQuery || hasTextQuery) && hasImagePath && wantsSemantic;

    auto embedText = [&](const std::string& q) {
        return models.tensorToBlob(models.siglip.getEmbedding(q).get());
    };

    auto processImagePath = [&] {
        if (!fs::is_regular_file(imagePath)) return;
        cv::Mat mat = cv::imread(imagePath);
        if (mat.empty()) return;

        if (wantsHash) {
            result.imageHash = models.hash(mat);
        } else {
            result.imageByImageSemantic = models.tensorToBlob(models.siglip.getEmbedding(mat).get());
        }
    };

    if (hasTextExact) result.textExact = textExact;

    if (!overlap) {
        if (hasImageQuery) result.imageSemantic = embedText(imageQuery);
        if (hasTextQuery)  result.textSemantic  = embedText(textQuery);
        if (hasImagePath)  processImagePath();
        return result;
    }

    // Capture imageSemantic/textSemantic depending on which is present, and process that one as well
    auto& firstSlot = hasImageQuery ? result.imageSemantic : result.textSemantic;
    auto pending = models.siglip.getEmbedding(hasImageQuery ? imageQuery : textQuery);

    processImagePath();
    firstSlot = models.tensorToBlob(pending.get());

    // Second text embedding was deliberately held back so the image embedding got the model first
    if (hasImageQuery && hasTextQuery) result.textSemantic = embedText(textQuery);

    return result;
}

// int main() {
//     std::string line = "Alice Smith,28,94.5";
//     std::istringstream iss(line);

//     std::string name, ageStr, scoreStr;
//     if (std::getline(iss, name, ',') &&
//         std::getline(iss, ageStr, ',') &&
//         std::getline(iss, scoreStr)) {
//         int age = std::stoi(ageStr);
//         double score = std::stod(scoreStr);
//         std::cout << name << " | " << age << " | " << score << '\n';
//     }
// }

std::vector<const ImageInfo*> SearchService::getImagesWithText(const std::vector<ImageInfo>& vec, std::string_view query) {
    if (vec.empty()) {
        return {};
    }

    std::vector<const ImageInfo*> results;

    // Empty query matches everything (same behavior as std::string::find(""))
    if (query.empty()) {
        results.reserve(vec.size());
        for (const auto& info : vec) {
            results.push_back(&info);
        }
        return results;
    }

    const auto searcher = std::boyer_moore_searcher(query.begin(), query.end());
    constexpr size_t PARALLEL_THRESHOLD = 5000;

    if (vec.size() <= PARALLEL_THRESHOLD) {
        for (const auto& info : vec) {
            if (std::search(info.text.begin(), info.text.end(), searcher) != info.text.end()) {
                results.push_back(&info);
            }
        }
    } else {
        std::vector<uint8_t> matches(vec.size(), 0);

        std::transform(std::execution::par, vec.begin(), vec.end(), matches.begin(),
            [&searcher](const ImageInfo& info) -> uint8_t {
                return std::search(info.text.begin(), info.text.end(), searcher) != info.text.end();
            });

        const size_t matchCount = std::count(matches.begin(), matches.end(), 1);
        results.reserve(matchCount);

        for (size_t i = 0; i < vec.size(); ++i) {
            if (matches[i]) {
                results.push_back(&vec[i]);
            }
        }
    }

    return results;
}

std::vector<ImageInfo> SearchService::searchImages(const std::vector<ImageInfo>& vec, const SearchQuery& query) {
    std::vector<const ImageInfo*> candidates;

    if (query.textExact.has_value()) {
        candidates = getImagesWithText(vec, *query.textExact);
    } else {
        candidates.reserve(vec.size());
        for (const ImageInfo& img : vec) {
            candidates.push_back(&img);
        }
    }

    // TODO: Narrow `candidates` in place with any remaining filters before copying any ImageInfo:
    // std::erase_if(candidates, [&](const ImageInfo* img) {
    //     return img->otherField != query.otherField;
    // });
    // BUT SORT

    // Materialize only the final surviving matches (single allocation, single copy per match)
    std::vector<ImageInfo> results;
    results.reserve(candidates.size());
    for (const ImageInfo* img : candidates) {
        results.push_back(*img);
    }

    return results;
}
