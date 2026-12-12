#include "ocr_model.h"
#include "siglip_model.h"
#include <lib/workers.h>
#include <lib/image_info.h>
#include <atomic>
#include <lib/search_query.h>
#include <string>
#include <functional>
#include <utility>


void ocrHouse(rpocr::OCR&& ocr) {

}

void siglipHouse(torch::jit::script::Module model) {

}

void ocr_process(std::string& path) {
    
}


void siglip_process(std::string& path) {

}


void loadModels(std::atomic_flag stop) { // start
    TaskWorker<std::vector<rpocr::Result>(const rpocr::Image&)> ocrWorker{};
    TaskWorker<std::vector<rpocr::Result>(const rpocr::Image&)> siglipWorker{};

    auto ocr = getOCR();
    auto siglip = getSiglip2();
    // FIXME
    ocrWorker.start(std::move(ocr), ocr.Recognize);

    // ocrWorker.run(rpocr::LoadPPM("image.ppm"))
    
    
    // FIXME
    auto siglip = getSiglip2();
    stop.wait(true);
}

