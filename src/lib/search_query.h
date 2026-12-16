#pragma once
#include <string>
#include <optional>


struct SearchQuery {
    const std::optional<std::string> imageSemantic;
    const std::optional<std::string> textSemantic;
    const std::optional<std::string> textExact;
    const std::optional<std::string> imagePath;
    bool searchImageExact;

    constexpr SearchQuery(
      const std::string& pImageSemantic,
      const std::string& pTextSemantic,
      const std::string& pTextExact,
      const std::string& pImagePath,
      bool pSearchImageExact
    ) noexcept : imageSemantic(pImageSemantic),
                 textSemantic(pTextSemantic),
                 textExact(pTextExact),
                 imagePath(pImagePath),
                 searchImageExact(pSearchImageExact) {}
};

