#include "model_runtime.h"

XXH64_hash_t Models::hash(const cv::Mat& img) {
    // Ensure matrix memory is contiguous before hashing raw data pointer
    cv::Mat continuousImg = img.isContinuous() ? img : img.clone();
    size_t byteSize = continuousImg.total() * continuousImg.elemSize();
    
    return static_cast<int64>(XXH3_64bits(continuousImg.data, byteSize));
}

XXH64_hash_t Models::hash(const std::string& text) {
    return static_cast<int64>(XXH3_64bits(text.data(), text.size()));
}

Models::Models() : ocr{OCRModel::getInstance()}, siglip{SiglipModel(getSiglipImageModel(), getSiglipTextModel())} {}

