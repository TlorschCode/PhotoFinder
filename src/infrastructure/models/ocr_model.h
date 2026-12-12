#include <rapidocrlite/rapidocrlite.hpp>
#include <vector>


extern rpocr::OCR getOCR(const rpocr::Options& options = rpocr::Options{});
extern std::vector<rpocr::Result> getText(rpocr::OCR& ocr, std::string& path);
