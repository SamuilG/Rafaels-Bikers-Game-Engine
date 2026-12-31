#include "../../Source/Runtime/Renderer/RenderUtilities/ReferenceExr.hpp"

#include <iostream>
#include <sstream>
#include <string>
#include <string_view>

namespace {
using engine::WriteReferenceExr;

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(#expr); } while (false)

struct Reader {
    std::string_view bytes;
    size_t pos = 0;

    uint64_t number(unsigned count = 4) {
        uint64_t value = 0;
        for (unsigned i = 0; i < count; ++i)
            value |= uint64_t(static_cast<unsigned char>(bytes.at(pos++))) << (8 * i);
        return value;
    }

    std::string_view text() {
        const auto start = pos;
        while (bytes.at(pos++) != 0) {}
        return bytes.substr(start, pos - start - 1);
    }

    void attribute(std::string_view name, std::string_view type, unsigned length) {
        CHECK(text() == name);
        CHECK(text() == type);
        CHECK(number() == length);
    }
};

struct Sink : std::streambuf {
    std::string data;
    size_t limit = SIZE_MAX;
    std::streamsize xsputn(const char* src, std::streamsize count) override {
        if (size_t(count) > limit - data.size())
            return 0;
        data.append(src, size_t(count));
        return count;
    }
};

template<class Error, class F>
void expectError(F run) {
    try { run(); }
    catch (const Error&) { return; }
    throw std::runtime_error("Expected exception");
}

void testFile(bool sceneMatch) {
    const float pixels[] = {-2, 0.25f, 3, 91, 4, 5, 6, 92,
                             7, 8, 9, 93, 10, 11, -0.5f, 94};
    Sink sink;
    std::ostream out(&sink);
    WriteReferenceExr(out, 2, 2, pixels, 513, 8, 3, sceneMatch);
    Reader r{sink.data};
    CHECK(r.number() == 0x01312f76);
    CHECK(r.number() == 2);
    r.attribute("channels", "chlist", 55);
    for (auto name : {"B", "G", "R"}) {
        CHECK(r.text() == name);
        CHECK(r.number() == 2);
        CHECK(r.number() == 0);
        CHECK(r.number() == 1);
        CHECK(r.number() == 1);
    }
    CHECK(r.text().empty());
    r.attribute("compression", "compression", 1);
    CHECK(r.number(1) == 0);
    for (auto name : {"dataWindow", "displayWindow"}) {
        r.attribute(name, "box2i", 16);
        CHECK(r.number(8) == 0);
        CHECK(r.number() == 1);
        CHECK(r.number() == 1);
    }
    r.attribute("lineOrder", "lineOrder", 1);
    CHECK(r.number(1) == 0);
    r.attribute("pixelAspectRatio", "float", 4);
    CHECK(r.number() == 0x3f800000);
    r.attribute("screenWindowCenter", "v2f", 8);
    CHECK(r.number(8) == 0);
    r.attribute("screenWindowWidth", "float", 4);
    CHECK(r.number() == 0x3f800000);
    r.attribute("steerSamples", "int", 4);
    CHECK(r.number() == 513);
    r.attribute("steerMaxBounces", "int", 4);
    CHECK(r.number() == 8);
    r.attribute("steerDebugView", "int", 4);
    CHECK(r.number() == 3);
    if (sceneMatch) {
        r.attribute("steerPathTracingMode", "int", 4);
        CHECK(r.number() == 1);
    }
    CHECK(r.text().empty());
    const uint64_t offsets[] = {r.number(8), r.number(8)};
    const float expected[][6] = {{3, 6, 0.25f, 5, -2, 4}, {9, -0.5f, 8, 11, 7, 10}};
    for (unsigned y = 0; y < 2; ++y) {
        CHECK(offsets[y] == r.pos);
        CHECK(r.number() == y);
        CHECK(r.number() == 24);
        for (float value : expected[y])
            CHECK(r.number() == std::bit_cast<uint32_t>(value));
    }
    CHECK(r.pos == sink.data.size());

    Sink shortSink;
    shortSink.limit = sink.data.size() - 1;
    std::ostream failing(&shortSink);
    expectError<std::ios_base::failure>([&] { WriteReferenceExr(failing, 2, 2, pixels, 513, 8, 3, sceneMatch); });
}

void testArguments() {
    std::ostringstream out;
    const float pixel[4]{};
    expectError<std::invalid_argument>([&] { WriteReferenceExr(out, 0, 1, {}, 1, 1, 0); });
    expectError<std::invalid_argument>([&] { WriteReferenceExr(out, 1, 0, {}, 1, 1, 0); });
    expectError<std::invalid_argument>([&] { WriteReferenceExr(out, 1, 2, pixel, 1, 1, 0); });
    expectError<std::invalid_argument>([&] { WriteReferenceExr(out, 1, 1, {}, 1, 1, 0); });
    expectError<std::overflow_error>([&] { WriteReferenceExr(out, UINT32_MAX, UINT32_MAX, {}, 1, 1, 0); });
    expectError<std::overflow_error>([&] { WriteReferenceExr(out, INT32_MAX / 12 + 1, 1, {}, 1, 1, 0); });
    expectError<std::overflow_error>([&] { WriteReferenceExr(out, 1, 1, pixel, UINT32_MAX, 1, 0); });
    CHECK(out.str().empty());
}
} // namespace

int main() try {
    testFile(false);
    testFile(true);
    testArguments();
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
