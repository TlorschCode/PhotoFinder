#include "siglip_model.h"
// #include <utility>
#include <stdexcept>

SiglipModel::SiglipModel(
    torch::jit::script::Module imageModel,
    torch::jit::script::Module textModel
) noexcept
    : image_model(std::move(imageModel)), text_model(std::move(textModel)) {}


torch::Tensor SiglipModel::getEmbedding(const torch::Tensor& tensor, EmbeddingType embeddingType) {
    torch::NoGradGuard no_grad;
    if (embeddingType == EmbeddingType::IMAGE) {
        return image_model.forward({tensor}).toTensor();
    } else if (embeddingType == EmbeddingType::TEXT) {
        return text_model.forward({tensor}).toTensor();
    } else {
        throw std::runtime_error("ERROR: Embedding type not accounted for.");
    }
}

torch::jit::script::Module getSiglipImageModel(bool) {
    auto model = torch::jit::load("model_dependencies/siglip2_vision.pt");
    model.eval();

    return model;
}

torch::jit::script::Module getSiglipTextModel(bool) {
    auto model = torch::jit::load("model_dependencies/siglip2_text.pt");
    model.eval();

    return model;
}

torch::Tensor SiglipModel::preprocessImage(const std::string& path) {
    // Resize to model input dimensions
    cv::Mat image = cv::imread(path, cv::IMREAD_COLOR);
    cv::Mat resized;
    cv::resize(image, resized, cv::Size(224, 224), cv::INTER_CUBIC);

    // Convert BGR -> RGB
    cv::cvtColor(resized, resized, cv::COLOR_BGR2RGB);

    // Convert to float [0, 1]
    resized.convertTo(resized, CV_32FC3, 1.0 / 255.0);

    // Convert OpenCV Mat -> Torch Tensor
    torch::Tensor tensor = torch::from_blob(
        resized.data,
        {224, 224, 3},
        torch::kFloat32
    ).clone();

    // HWC -> CHW
    tensor = tensor.permute({2, 0, 1});

    // Normalize
    tensor = (tensor - 0.5) / 0.5;

    // Add batch dimension
    tensor = tensor.unsqueeze(0);

    return tensor;
}
