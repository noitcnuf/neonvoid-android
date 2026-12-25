#pragma once
#include <string>
#include <vector>
#include "../core/math_types.h"
#include "../core/engine.h"

namespace FontSystem {
    void init();
    // target == nullptr: global instanceBufferCPU (varsayılan). Aksi halde verilen buffer'a yazar.
    void batchText(const std::string& text, float x, float y, float scale, const Color& color,
                   std::vector<InstanceDataColorCompressed>* target = nullptr);
    float getTextWidth(const std::string& text, float scale);
}

