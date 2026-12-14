#define XXH_INLINE_ALL
#include <xxHash/xxhash.h>
#include "ocr_model.h"
#include "siglip_model.h"
#include <lib/workers.h>
#include <torch/torch.h>

struct Models {
    OCRModel& ocr;
    SiglipModel siglip;
    XXH64_hash_t hashCvMat(const cv::Mat& img);

    Models();
};