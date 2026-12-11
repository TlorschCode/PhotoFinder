#include <string>
#include <optional>

using namespace std;

struct SearchQuery {
    const optional<string> imageSemantic;
    const optional<string> textSemantic;
    const optional<string> textExact;
    const optional<string> imagePath;
    bool searchImageExact;

    constexpr SearchQuery(string& pImageSemantic, string& pTextSemantic, string& pTextExact, string& pImagePath, bool pSearchImageExact) noexcept 
    : imageSemantic(pImageSemantic),
      textSemantic(pTextSemantic),
      textExact(pTextExact),
      imagePath(pImagePath),
      searchImageExact(pSearchImageExact) {}
};

