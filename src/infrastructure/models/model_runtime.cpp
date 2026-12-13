#include "ocr_model.h"
#include "siglip_model.h"
#include <lib/workers.h>
#include <string>
#include <functional>
#include <utility>
#include <torch/torch.h>
#include <opencv2/opencv.hpp>


class ModelRuntime {
private:
    TaskWorker<std::vector<rpocr::Result>(const rpocr::Image&)> ocrWorker{};
    TaskWorker<torch::Tensor(const torch::Tensor& image_tensor)> siglipWorker{};
    rpocr::OCR ocr;
    SiglipModel siglip;
public:
    bool loadModels() { // start
        ocr = getOCR();
        siglip = SiglipModel(getSiglipImageModel(), getSiglipTextModel());

        ocrWorker.start(std::move(ocr), &rpocr::OCR::Recognize);
        siglipWorker.start(std::move(siglip), &SiglipModel::getEmbedding);

        return true;
    }

    void stopModels() {
        if (ocrWorker.isRunning()) ocrWorker.stop();
        if (siglipWorker.isRunning()) siglipWorker.stop();
    }

    std::future<std::vector<rpocr::Result>> recognizeText(const std::string& path) {
        return ocrWorker.run(rpocr::LoadPPM(path));
    }

    // FIXME
    std::future<std::vector<rpocr::Result>> getTextEmbedding(const rpocr::Image& image) {
        return siglipWorker.run(preprocessImage());
    }

    ~ModelRuntime() {
        stopModels();
    }
};

