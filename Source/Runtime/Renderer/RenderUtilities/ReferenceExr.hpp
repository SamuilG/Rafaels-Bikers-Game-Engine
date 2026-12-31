#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <ostream>
#include <span>
#include <stdexcept>
#include <vector>

namespace engine {

inline void WriteReferenceExr(std::ostream& out, uint32_t width, uint32_t height,
                              std::span<const float> rgba, uint32_t samples,
                              uint32_t maxBounces, uint32_t debugView, bool sceneMatch = false)
{
    static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
    if (!width || !height)
        throw std::invalid_argument("Empty EXR window");
    // EXR chunk lengths and int attributes are signed. These bounds also keep
    // the complete file (including 16 bytes per line of overhead) within uint64_t.
    if (width > INT32_MAX / 12 || height > INT32_MAX / 2 ||
        samples > INT32_MAX || maxBounces > INT32_MAX || debugView > INT32_MAX)
        throw std::overflow_error("EXR dimensions or metadata out of range");
    const uint64_t pixels = uint64_t(width) * height;
    if (pixels > SIZE_MAX / (4 * sizeof(float)))
        throw std::overflow_error("RGBA buffer too large");
    if (rgba.size() != pixels * 4)
        throw std::invalid_argument("Incorrect RGBA buffer length");

    std::vector<unsigned char> buffer;
    auto u32 = [&](uint32_t value) {
        for (unsigned shift = 0; shift < 32; shift += 8)
            buffer.push_back(static_cast<unsigned char>(value >> shift));
    };
    auto text = [&](const char* s) {
        do { buffer.push_back(static_cast<unsigned char>(*s)); } while (*s++);
    };
    auto attribute = [&](const char* name, const char* type, uint32_t size) {
        text(name);
        text(type);
        u32(size);
    };
    auto flushBuffer = [&] {
        out.write(reinterpret_cast<const char*>(buffer.data()),
                  static_cast<std::streamsize>(buffer.size()));
        if (!out)
            throw std::ios_base::failure("EXR write failed");
        buffer.clear();
    };

    u32(20000630);
    u32(2);
    attribute("channels", "chlist", 3 * 18 + 1);
    for (const char* name : {"B", "G", "R"}) {
        text(name);
        u32(2); // FLOAT
        u32(0); // pLinear and three reserved bytes
        u32(1);
        u32(1);
    }
    buffer.push_back(0);
    attribute("compression", "compression", 1);
    buffer.push_back(0);
    for (const char* name : {"dataWindow", "displayWindow"}) {
        attribute(name, "box2i", 16);
        u32(0);
        u32(0);
        u32(width - 1);
        u32(height - 1);
    }
    attribute("lineOrder", "lineOrder", 1);
    buffer.push_back(0);
    attribute("pixelAspectRatio", "float", 4);
    u32(std::bit_cast<uint32_t>(1.0f));
    attribute("screenWindowCenter", "v2f", 8);
    u32(0);
    u32(0);
    attribute("screenWindowWidth", "float", 4);
    u32(std::bit_cast<uint32_t>(1.0f));
    attribute("steerSamples", "int", 4);
    u32(samples);
    attribute("steerMaxBounces", "int", 4);
    u32(maxBounces);
    attribute("steerDebugView", "int", 4);
    u32(debugView);
    if (sceneMatch) {
        attribute("steerPathTracingMode", "int", 4);
        u32(1);
    }
    buffer.push_back(0);

    // Fixed-size chunks let us emit absolute offsets without seeking.
    const uint32_t rowBytes = width * 12;
    uint64_t offset = buffer.size() + 8ULL * height;
    for (uint32_t y = 0; y < height; ++y) {
        u32(static_cast<uint32_t>(offset));
        u32(static_cast<uint32_t>(offset >> 32));
        offset += 8ULL + rowBytes;
        if (buffer.size() >= 65536)
            flushBuffer();
    }
    if (!buffer.empty())
        flushBuffer();

    buffer.reserve(rowBytes + 8);
    for (uint32_t y = 0; y < height; ++y) {
        u32(y);
        u32(rowBytes);
        const auto row = rgba.subspan(std::size_t(y) * width * 4, width * 4);
        for (unsigned channel : {2u, 1u, 0u})
            for (std::size_t i = channel; i < row.size(); i += 4)
                u32(std::bit_cast<uint32_t>(row[i]));
        flushBuffer();
    }
}

} // namespace engine
