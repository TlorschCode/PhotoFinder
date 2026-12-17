#pragma once

#include <torch/serialize.h>
#define XXH_INLINE_ALL
#include <xxHash/xxhash.h>
#include <lib/short_types.h>
#include "ocr_model.h"
#include "siglip_model.h"
#include <lib/workers.h>
#include <torch/torch.h>

struct Models {
    OCRModel& ocr;
    SiglipModel siglip;
    XXH64_hash_t hash(const cv::Mat& img);
    XXH64_hash_t hash(const std::string& text);
    
    inline cv::Mat getMat(const std::string& path) {
        return cv::imread(path, cv::IMREAD_COLOR);
    }

    inline std::vector<char> tensorToBlob(const torch::Tensor& tensor) {
        torch::Tensor cpu_tensor = tensor.cpu();
        return torch::pickle_save(cpu_tensor);
    }

    inline torch::Tensor blobToTensor(const std::vector<char>& blob) {
        torch::IValue iv = torch::pickle_load(blob);
        return iv.toTensor();
    }

    inline torch::Tensor cosineSim(const torch::Tensor& t1, const torch::Tensor& t2) {
        return torch::nn::functional::cosine_similarity(
            t1, t2, torch::nn::functional::CosineSimilarityFuncOptions().dim(0)
        );
    }
    

    Models();
};