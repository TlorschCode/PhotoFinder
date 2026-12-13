#include "ocr_model.h"
#include "siglip_model.h"
#include <lib/workers.h>
#include <string>
#include <torch/torch.h>
#include <opencv2/opencv.hpp>
#include <optional>
#include <stdexcept>


class ModelRuntime {
private:
    std::optional<rpocr::OCR> ocr;
    SiglipModel siglip;
    TaskWorker<std::vector<rpocr::Result>(const rpocr::Image&)> ocrWorker{};
    TaskWorker<torch::Tensor(const torch::Tensor&, EmbeddingType)> siglipWorker{};
public:
    bool loadModels() { // start
        if (!ocrWorker.isStopped() || !siglipWorker.isStopped())
            throw std::runtime_error("Models are already loaded.");

        ocr.emplace(getOCR());
        siglip = SiglipModel(getSiglipImageModel(), getSiglipTextModel());
        siglipWorker.start(siglip, &SiglipModel::getEmbedding);

        return true;
    }

    void stopModels() {
        ocrWorker.stop();
        siglipWorker.stop();
    }

    std::future<std::vector<rpocr::Result>> recognizeText(const std::string& path) {
        return ocrWorker.run(rpocr::LoadPPM(path));
    }

    ~ModelRuntime() {
        stopModels();
    }
};

