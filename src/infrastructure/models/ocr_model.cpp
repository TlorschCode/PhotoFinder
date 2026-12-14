#include "ocr_model.h"
#include <windows.h>
#include <string>
#include <filesystem>


rpocr::OCR OCRModel::getOCR(const rpocr::Options& options) {
    wchar_t path[MAX_PATH] = { 0 };
    GetModuleFileNameW(NULL, path, MAX_PATH);
    
    std::filesystem::path exe_dir = std::filesystem::path(path).parent_path();
    std::filesystem::path model_dir = exe_dir / "ocr_model";
    
    return rpocr::OCR(model_dir.string(), "", "", options);
}

std::promise<std::vector<rpocr::Result>> OCRModel::recognizeText(const rpocr::Image& image) {
    std::promise<std::vector<rpocr::Result>> prom;
    prom.set_value(ocr.Recognize(image));
    return prom;
}

OCRModel::OCRModel() : ocr{getOCR(rpocr::Options{})} {}

