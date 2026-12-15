#include <infrastructure/models/siglip_model.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <iostream>


std::vector<char> loadEmbeddingBytes(const std::string& filepath) {
    std::ifstream file(filepath, std::ios::binary);
    if (!file.is_open()) {
        throw std::runtime_error("Failed to open file: " + filepath);
    }

    return std::vector<char>(
        (std::istreambuf_iterator<char>(file)),
        (std::istreambuf_iterator<char>())
    );
}


int main() {
    const char* imagePath = std::getenv("PHOTOFINDER_EMBEDDING_TEST_IMAGE");
    if (imagePath == nullptr || imagePath[0] == '\0') {
        std::cerr << "Set PHOTOFINDER_EMBEDDING_TEST_IMAGE to the image used "
                     "to create image_embedding.pkl.\n";
        return 2;
    }

    try {
        cv::Mat image = cv::imread(imagePath, cv::IMREAD_COLOR);
        if (image.empty()) {
            std::cerr << "Could not load embedding test image: " << imagePath << '\n';
            return 2;
        }

        SiglipModel model(
            getSiglipImageModel(),
            torch::jit::script::Module{}
        );
        torch::Tensor result = model.getEmbedding(image).get().cpu().contiguous();
        const auto* resultData = static_cast<const char*>(result.data_ptr());
        const auto resultSize = static_cast<std::size_t>(
            result.numel() * result.element_size()
        );
        std::vector<char> myBlob(resultData, resultData + resultSize);
        std::vector<char> theirBlob = loadEmbeddingBytes("image_embedding.bin");
        
        if (myBlob.size() != theirBlob.size() ||
            myBlob.size() % sizeof(float) != 0) {
            std::cerr << "The computed embedding has an unexpected size: "
                      << myBlob.size() << " bytes; reference has "
                      << theirBlob.size() << " bytes.\n";
            return 1;
        }

        double maxAbsoluteError = 0;
        double dotProduct = 0;
        double actualNormSquared = 0;
        double expectedNormSquared = 0;
        for (std::size_t offset = 0; offset < myBlob.size(); offset += sizeof(float)) {
            float actual;
            float expected;
            std::memcpy(&actual, myBlob.data() + offset, sizeof(actual));
            std::memcpy(&expected, theirBlob.data() + offset, sizeof(expected));
            dotProduct += static_cast<double>(actual) * expected;
            actualNormSquared += static_cast<double>(actual) * actual;
            expectedNormSquared += static_cast<double>(expected) * expected;
            maxAbsoluteError = std::max(
                maxAbsoluteError,
                std::abs(static_cast<double>(actual) - expected)
            );
        }
        const double cosineSimilarity = dotProduct /
            std::sqrt(actualNormSquared * expectedNormSquared);
        if (maxAbsoluteError > 1e-5) {
            std::cerr << std::setprecision(12)
                      << "The computed embedding differs from the reference "
                         "(max absolute error: "
                      << maxAbsoluteError << ", cosine similarity: "
                      << cosineSimilarity << ").\n";
            return 1;
        }

        std::cout << "Embedding matches the reference.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Embedding test failed: " << error.what() << '\n';
        return 1;
    }
}
