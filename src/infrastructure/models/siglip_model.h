#pragma once

#include <torch/torch.h>
#include <torch/script.h>
#include <opencv2/opencv.hpp>
#include <string>
#include <future>
#include <tokenizers_cpp.h>
#include <utility>

torch::jit::script::Module getSiglipImageModel(bool debug = false);
torch::jit::script::Module getSiglipTextModel(bool debug = false);


class SiglipModel {
private:
    torch::jit::script::Module image_model;
    torch::jit::script::Module text_model;
    std::unique_ptr<tokenizers::Tokenizer> tokenizer;
    static SiglipModel& getInstance(torch::jit::script::Module&& imageModel, torch::jit::script::Module&& textModel) {
        // Initialized once, guaranteed thread-safe since C++11
        static SiglipModel instance{std::move(imageModel), std::move(textModel)};
        return instance;
    }


    // 2. Delete copy and move operations to prevent duplication
    SiglipModel(const SiglipModel&) = delete;
    SiglipModel& operator=(const SiglipModel&) = delete;
    SiglipModel(SiglipModel&&) = delete;
    SiglipModel& operator=(SiglipModel&&) = delete;

public:
    SiglipModel(torch::jit::script::Module&& imageModel, torch::jit::script::Module&& textModel);
    torch::Tensor tokenizeImage(const cv::Mat& image);
    torch::Tensor tokenizeImage(cv::Mat&& image);
    
    torch::Tensor tokenizeText(const std::string& text);
    torch::Tensor tokenizeText(std::string&& text);

    std::future<torch::Tensor> getEmbedding(std::string data);

    std::future<torch::Tensor> getEmbedding(cv::Mat data);
};
