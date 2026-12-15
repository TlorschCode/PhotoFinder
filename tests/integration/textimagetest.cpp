
#include <infrastructure/models/siglip_model.h>

#include <opencv2/imgcodecs.hpp>

#include <cmath>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>


struct Thing {
    std::string path;
    std::string name;
    cv::Mat mat;
    torch::Tensor embedding;
    double similarity = 0.0;

    Thing(const std::string& path_, const std::string& name_)
        : path(path_), name(name_) {}
};


// Move an embedding to CPU and ensure it uses contiguous float32 storage.
// This also matches your Python embedding2bytes() conversion.
torch::Tensor prepareEmbedding(torch::Tensor tensor) {
    if (!tensor.defined() || tensor.numel() == 0) {
        throw std::runtime_error("Received an invalid or empty embedding.");
    }

    return tensor.detach()
        .to(torch::kCPU)
        .to(torch::kFloat32)
        .contiguous();
}


double cosineSimilarity(
    const torch::Tensor& a,
    const torch::Tensor& b
) {
    if (!a.defined() || !b.defined()) {
        throw std::runtime_error("Cannot compare undefined tensors.");
    }

    if (a.scalar_type() != torch::kFloat32 ||
        b.scalar_type() != torch::kFloat32) {
        throw std::runtime_error("Expected float32 embeddings.");
    }

    if (a.numel() == 0 || a.numel() != b.numel()) {
        throw std::runtime_error("Embedding dimensions do not match.");
    }

    const float* aData = a.data_ptr<float>();
    const float* bData = b.data_ptr<float>();

    double dotProduct = 0.0;
    double normASquared = 0.0;
    double normBSquared = 0.0;

    for (int64_t i = 0; i < a.numel(); ++i) {
        const double av = aData[i];
        const double bv = bData[i];

        if (!std::isfinite(av) || !std::isfinite(bv)) {
            throw std::runtime_error("Embedding contains non-finite values.");
        }

        dotProduct += av * bv;
        normASquared += av * av;
        normBSquared += bv * bv;
    }

    if (normASquared <= 0.0 || normBSquared <= 0.0) {
        throw std::runtime_error("Cannot calculate similarity for a zero-norm embedding.");
    }

    return dotProduct / std::sqrt(normASquared * normBSquared);
}


int main() {
    std::vector<Thing> things = {
        {
            R"(C:\Users\thoma\VS-Code Programs\REAL PROJECTS\PhotoFinderBackend\assets\dog.png)",
            "dog"
        },
        {
            R"(C:\Users\thoma\VS-Code Programs\REAL PROJECTS\PhotoFinderBackend\assets\man_computer.png)",
            "computer"
        },
        {
            R"(C:\Users\thoma\VS-Code Programs\REAL PROJECTS\PhotoFinderBackend\assets\piano.jpg)",
            "piano"
        }
    };

    const std::string prompt = "An image of a dog";

    try {
        // Validate image paths.
        for (Thing& thing : things) {
            thing.mat = cv::imread(thing.path, cv::IMREAD_COLOR);

            if (thing.mat.empty()) {
                std::cerr << "Could not load image: " << thing.name
                          << " (" << thing.path << ")\n";
                return 2;
            }
        }

        // Initialize model.
        SiglipModel model(
            getSiglipImageModel(),
            getSiglipTextModel()
        );

        // Generate image embeddings.
        for (Thing& thing : things) {
            thing.embedding = prepareEmbedding(
                model.getEmbedding(thing.mat).get()
            );
        }

        // Generate text embedding.
        torch::Tensor textEmbedding = prepareEmbedding(
            model.getEmbedding(prompt).get()
        );

        // Calculate cosine similarities.
        for (Thing& thing : things) {
            thing.similarity = cosineSimilarity(
                thing.embedding,
                textEmbedding
            );
        }

        // Display results.
        std::cout << "Prompt: " << prompt << "\n\n";
        std::cout << std::fixed << std::setprecision(6);

        for (const Thing& thing : things) {
            std::cout << thing.name << ": "
                      << thing.similarity << '\n';
        }

        std::cout << "\nFinished.\n";
        return 0;

    } catch (const std::exception& error) {
        std::cerr << "Embedding test failed: "
                  << error.what() << '\n';
        return 1;
    }
}
