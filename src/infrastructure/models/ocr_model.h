#pragma once

#include <rapidocrlite/rapidocrlite.hpp>
#include <future>

class OCRModel {
public:
    static OCRModel& getInstance() {
        // Initialized once, guaranteed thread-safe since C++11
        static OCRModel instance; 
        return instance;
    }

    std::promise<std::vector<rpocr::Result>> recognizeText(const rpocr::Image& image);

    // 2. Delete copy and move operations to prevent duplication
    OCRModel(const OCRModel&) = delete;
    OCRModel& operator=(const OCRModel&) = delete;
    OCRModel(OCRModel&&) = delete;
    OCRModel& operator=(OCRModel&&) = delete;

private:
    rpocr::OCR ocr;
    OCRModel();
    
    rpocr::OCR getOCR(const rpocr::Options& options);
};


