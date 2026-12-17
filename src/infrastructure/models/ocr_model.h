#pragma once

#include <rapidocrlite/rapidocrlite.hpp>
#include <opencv2/opencv.hpp>
#include <future>

class OCRModel {
public:
    static OCRModel& getInstance() {
        // Initialized once, guaranteed thread-safe since C++11
        static OCRModel instance; 
        return instance;
    }

    std::future<std::vector<rpocr::Result>> recognizeText(const rpocr::Image& image);

    std::string resultsToText(std::vector<rpocr::Result> results, float confidenceCutoff = 0.5f);

    rpocr::Image MatToRpocrImage(const cv::Mat& bgr_mat) {
        // 1. Convert BGR (OpenCV default) to RGB
        cv::Mat rgb;
        if (bgr_mat.channels() == 3) {
            cv::cvtColor(bgr_mat, rgb, cv::COLOR_BGR2RGB);
        } else if (bgr_mat.channels() == 1) {
            cv::cvtColor(bgr_mat, rgb, cv::COLOR_GRAY2RGB);
        } else if (bgr_mat.channels() == 4) {
            cv::cvtColor(bgr_mat, rgb, cv::COLOR_BGRA2RGB);
        }

        // 2. Ensure 8-bit unsigned depth and tightly packed (contiguous) memory
        if (rgb.depth() != CV_8U) {
            rgb.convertTo(rgb, CV_8U);
        }
        if (!rgb.isContinuous()) {
            rgb = rgb.clone();
        }

        // 3. Construct rpocr::Image (check rapidocrlite.hpp for exact field names:
        //    typically width, height, and std::vector<uint8_t> rgb / data)
        rpocr::Image img;
        img.width = rgb.cols;
        img.height = rgb.rows;
        img.rgb.assign(rgb.data, rgb.data + rgb.total() * rgb.elemSize());

        return img;
    }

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


