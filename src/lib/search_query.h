#pragma once

#include <optional>
#include <string>
#include "short_types.h"

struct SearchQuery {
    std::optional<Blob> imageSemantic;
    std::optional<Blob> textSemantic;
    std::optional<std::string> textExact;
    std::optional<Hash> imageHash;
    std::optional<Blob> imageByImageSemantic;

    constexpr SearchQuery(
      std::optional<Blob> pImageQuery,
      std::optional<Blob> pTextQuery,
      std::optional<std::string> pTextExact,
      std::optional<Hash> pImageHash,
      std::optional<Hash> pImageByImageSemantic
    ) noexcept : imageSemantic(pImageQuery),
                 textSemantic(pTextQuery),
                 textExact(pTextExact),
                 imageHash(pImageHash),
                 imageByImageSemantic(pImageByImageSemantic) {}

    constexpr SearchQuery() : 
        imageSemantic(std::nullopt),
        textSemantic(std::nullopt),
        textExact(std::nullopt),
        imageHash(std::nullopt),
        imageByImageSemantic(std::nullopt) {}

};
