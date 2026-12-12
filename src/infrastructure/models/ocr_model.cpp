#include "ocr_model.h"
#include <windows.h>
#include <string>
#include <filesystem>



rpocr::OCR getOCR(const rpocr::Options& options = rpocr::Options{}) {
    wchar_t path[MAX_PATH] = { 0 };
    GetModuleFileNameW(NULL, path, MAX_PATH);
    
    std::filesystem::path exe_dir = std::filesystem::path(path).parent_path();
    std::filesystem::path model_dir = exe_dir / "ocr_model";
    
    return rpocr::OCR(model_dir.string(), "", "", options);
}
