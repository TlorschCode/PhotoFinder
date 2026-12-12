#include "siglip_model.h"
#include <iostream>
#include <vector>


torch::jit::script::Module getSiglip2(bool _debug = false) {
    auto model = torch::jit::load("siglip2_vision.pt");
    model.eval();

    return model;
}

torch::Tensor getImageEmbedding(torch::jit::script::Module& model, const torch::Tensor& image_tensor) {
    torch::NoGradGuard no_grad;

    std::vector<torch::jit::IValue> inputs;
    inputs.push_back(image_tensor);

    at::Tensor output = model.forward(inputs).toTensor();

    return output;
}
