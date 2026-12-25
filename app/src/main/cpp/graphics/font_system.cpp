#include "font_system.h"
#include "../core/engine.h"
#include <cstdint>
#include <algorithm>
#include <cmath>

namespace FontSystem {
    struct SegmentTransform {
        Vec2 pos;
        float rot;
        float len;
    };

    std::vector<SegmentTransform> fontSegments;
    std::vector<uint16_t> fontMap(128, 0);

    void init() {
        float w = 0.5f;
        float h = 1.0f;
        float hm = 0.0f;

        struct LineDef { float x1, y1, x2, y2; };
        std::vector<LineDef> defs = {
            {-w, h, w, h}, {-w, -h, w, -h}, {-w, hm, 0, hm}, {0, hm, w, hm},
            {-w, hm, -w, h}, {w, hm, w, h}, {-w, -h, -w, hm}, {w, -h, w, hm},
            {0, hm, 0, h}, {0, -h, 0, hm}, {-w, h, 0, hm}, {w, h, 0, hm},
            {-w, -h, 0, hm}, {w, -h, 0, hm}
        };

        fontSegments.clear();
        for(const auto& d : defs) {
            float dx = d.x2 - d.x1;
            float dy = d.y2 - d.y1;
            float len = std::sqrt(dx*dx + dy*dy);
            float rot = std::atan2(dy, dx);
            fontSegments.push_back({{ (d.x1+d.x2)*0.5f, (d.y1+d.y2)*0.5f }, rot, len});
        }

        auto SET = [](std::vector<int> idxs) -> uint16_t {
            uint16_t mask = 0;
            for(int i : idxs) mask |= (1 << i);
            return mask;
        };

        fontMap['0'] = SET({0,1,4,5,6,7});
        fontMap['1'] = SET({5,7});
        fontMap['2'] = SET({0,5,2,3,6,1});
        fontMap['3'] = SET({0,5,3,7,1});
        fontMap['4'] = SET({4,2,3,5,7});
        fontMap['5'] = SET({0,4,2,3,7,1});
        fontMap['6'] = SET({0,4,6,1,7,2,3});
        fontMap['7'] = SET({0,5,7});
        fontMap['8'] = SET({0,1,2,3,4,5,6,7});
        fontMap['9'] = SET({0,1,2,3,4,5,7});

        fontMap['A'] = SET({0,4,5,2,3,6,7});
        fontMap['B'] = SET({0,1,5,7,8,9});
        fontMap['C'] = SET({0,1,4,6});
        fontMap['D'] = SET({0,1,5,7,8,9});
        fontMap['E'] = SET({0,1,4,6,2});
        fontMap['F'] = SET({0,4,6,2});
        fontMap['G'] = SET({0,4,6,1,7,3});
        fontMap['H'] = SET({4,6,2,3,5,7});
        fontMap['I'] = SET({0,1,8,9});
        fontMap['J'] = SET({5,7,1,6});
        fontMap['K'] = SET({4,6,2,11,13});
        fontMap['L'] = SET({4,6,1});
        fontMap['M'] = SET({4,6,5,7,10,11});
        fontMap['N'] = SET({4,6,5,7,10,13});
        fontMap['O'] = SET({0,1,4,5,6,7});
        fontMap['P'] = SET({0,4,5,2,3,6});
        fontMap['R'] = SET({0,4,5,2,3,6,13});
        fontMap['S'] = SET({0,4,2,3,7,1});
        fontMap['T'] = SET({0,8,9});
        fontMap['U'] = SET({4,6,5,7,1});
        fontMap['V'] = SET({4,6,12,11});
        fontMap['X'] = SET({10,11,12,13});
        fontMap['Y'] = SET({10,11,9});
        fontMap['Z'] = SET({0,1,11,12});
        fontMap[' '] = 0;
        fontMap['.'] = SET({9});
        fontMap[','] = SET({9});
        fontMap['%'] = SET({0,1,10,13});
    }

    void batchText(const std::string& text, float x, float y, float scale, const Color& color,
                   std::vector<InstanceDataColorCompressed>* target) {
        std::vector<InstanceDataColorCompressed>& out = target ? *target : instanceBufferCPU;
        float cursorX = x;
        float charWidth = 1.2f * scale;

        for (char c : text) {
            if (c == ' ') { cursorX += charWidth; continue; }

            uint16_t mask = fontMap[c];
            if (mask == 0 && c != ' ') mask = fontMap['?'];

            for (int i = 0; i < 14; ++i) {
                if ((mask >> i) & 1) {
                    const auto& seg = fontSegments[i];
                    float finalX = cursorX + seg.pos.x * scale;
                    float finalY = y + seg.pos.y * scale;
                    float finalLen = seg.len * scale;
                    out.push_back(compressInstanceData(finalX, finalY, seg.rot, finalLen,
                                                       color.r, color.g, color.b, color.a));
                }
            }
            cursorX += charWidth;
        }
    }

    float getTextWidth(const std::string& text, float scale) {
        if (text.empty()) return 0.0f;
        int len = text.length();
        return (len * 1.2f * scale) - (0.2f * scale);
    }
}

