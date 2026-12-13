#pragma once

#include <torch/torch.h>
#include <string>
#include <torch/script.h>
#include <opencv2/opencv.hpp>

torch::jit::script::Module getSiglipImageModel(bool debug = false);
torch::jit::script::Module getSiglipTextModel(bool debug = false);

enum class EmbeddingType{IMAGE, TEXT};

class SiglipModel {
private:
    torch::jit::script::Module image_model;
    torch::jit::script::Module text_model;

public:
    SiglipModel(
        torch::jit::script::Module imageModel,
        torch::jit::script::Module textModel
    ) noexcept;

    torch::Tensor preprocessImage(const std::string& path);
    torch::Tensor getEmbedding(const torch::Tensor& tensor, EmbeddingType embeddingType);
};
