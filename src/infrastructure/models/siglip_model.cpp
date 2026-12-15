#include "siglip_model.h"
#include "tokenizers_cpp.h"
#include <filesystem>
#include <fstream>
#include <opencv2/imgproc.hpp>
// #include <utility>

SiglipModel::SiglipModel(
    torch::jit::script::Module&& imageModel,
    torch::jit::script::Module&& textModel
) : image_model(std::move(imageModel)), text_model(std::move(textModel)) {
    std::ifstream file("model_dependencies/tokenizer.json", std::ios::binary);

    if (!file) throw std::runtime_error("Could not open tokenizer.json");

    std::string tokenizerJson{
        std::istreambuf_iterator<char>(file),
        std::istreambuf_iterator<char>()
    };

    tokenizer = tokenizers::Tokenizer::FromBlobJSON(tokenizerJson);
}


std::future<torch::Tensor> SiglipModel::getEmbedding(std::string text) {
    torch::NoGradGuard no_grad;
        
    std::promise<torch::Tensor> prom;
    std::vector<torch::jit::IValue> inputs;
    inputs.push_back(tokenizeText(text));
    prom.set_value(text_model.forward(std::move(inputs)).toTensor());
    
    return prom.get_future();
}

std::future<torch::Tensor> SiglipModel::getEmbedding(cv::Mat image) {
    torch::NoGradGuard no_grad;

    std::promise<torch::Tensor> prom;
    prom.set_value(image_model.forward({tokenizeImage(image)}).toTensor());
    return prom.get_future();
}

torch::jit::script::Module getSiglipImageModel(bool) {
    const auto modelPath = std::filesystem::absolute(
        "model_dependencies/siglip2_vision.pt"
    );
    std::ifstream modelFile(modelPath, std::ios::binary);
    if (!modelFile) {
        throw std::runtime_error(
            "Could not open SigLIP vision model: " + modelPath.string()
        );
    }
    auto model = torch::jit::load(modelFile);
    model.eval();

    return model;
}

torch::jit::script::Module getSiglipTextModel(bool) {
    const auto modelPath = std::filesystem::absolute(
        "model_dependencies/siglip2_text.pt"
    );
    std::ifstream modelFile(modelPath, std::ios::binary);
    if (!modelFile) {
        throw std::runtime_error(
            "Could not open SigLIP text model: " + modelPath.string()
        );
    }
    auto model = torch::jit::load(modelFile);
    model.eval();
    
    // std::cout << model.dump_to_str(/*print_method_bodies=*/true, /*print_attr_values=*/false, /*print_param_values=*/false) << std::endl;

    return model;
}


//| MARK: Tok Image
torch::Tensor SiglipModel::tokenizeImage(const cv::Mat& image) {
    // Resize to model input dimensions
    // cv::Mat image = cv::imread(path, cv::IMREAD_COLOR);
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

torch::Tensor SiglipModel::tokenizeImage(cv::Mat&& image) {
    // Resize to model input dimensions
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


//| MARK: Tok Text
torch::Tensor SiglipModel::tokenizeText(const std::string& text) {
    std::string normalized = text;

    // Lowercase ASCII characters
    std::transform(
        normalized.begin(),
        normalized.end(),
        normalized.begin(),
        [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        }
    );

    // Tokenize
    std::vector<int32_t> ids = tokenizer->Encode(normalized);

    // Get EOS / padding token ID
    int32_t eosId = tokenizer->TokenToId("</s>");
    int32_t padId = tokenizer->TokenToId("<pad>");

    if (padId < 0) throw std::runtime_error("Could not find PAD token.");
    if (eosId < 0) throw std::runtime_error("Could not find EOS token.");

    // Reserve one position for EOS
    if (ids.size() > 63)
        ids.resize(63);

    // Append EOS
    ids.push_back(eosId);

    // Pad to 64 tokens
    ids.resize(64, padId);

    // Convert to int64 for LibTorch
    std::vector<int64_t> tensorIds(ids.begin(), ids.end());

    return torch::tensor(
        tensorIds,
        torch::TensorOptions().dtype(torch::kInt64)
    ).unsqueeze(0);
}

torch::Tensor SiglipModel::tokenizeText(std::string&& text) {
    std::string normalized = text;

    // Lowercase ASCII characters
    std::transform(
        normalized.begin(),
        normalized.end(),
        normalized.begin(),
        [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        }
    );

    // Tokenize
    std::vector<int32_t> ids = tokenizer->Encode(normalized);

    // Get EOS / padding token ID
    int32_t eosId = tokenizer->TokenToId("</s>");

    if (eosId < 0)
        throw std::runtime_error("Could not find EOS token.");

    // Reserve one position for EOS
    if (ids.size() > 63)
        ids.resize(63);

    // Append EOS
    ids.push_back(eosId);

    // Pad to 64 tokens
    ids.resize(64, eosId);

    // Convert to int64 for LibTorch
    std::vector<int64_t> tensorIds(ids.begin(), ids.end());

    return torch::tensor(
        tensorIds,
        torch::TensorOptions().dtype(torch::kInt64)
    ).unsqueeze(0);
}