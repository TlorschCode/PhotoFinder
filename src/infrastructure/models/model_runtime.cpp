#include "model_runtime.h"

XXH64_hash_t Models::hashCvMat(const cv::Mat& img) {
    // Ensure matrix memory is contiguous before hashing raw data pointer
    cv::Mat continuousImg = img.isContinuous() ? img : img.clone();
    size_t byteSize = continuousImg.total() * continuousImg.elemSize();
    
    return XXH3_64bits(continuousImg.data, byteSize);
}

Models::Models() : ocr{OCRModel::getInstance()}, siglip{SiglipModel(getSiglipImageModel(), getSiglipTextModel())} {}

