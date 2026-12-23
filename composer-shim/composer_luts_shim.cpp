/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

// For a video that the GPU composes, for example while it is animated, stock's
// display HAL gives SurfaceFlinger a 3D table that turns the colors into those
// that the display hardware shows (Sony's tables in libhdr_somc.xml). But it is
// made for Qualcomm's changes to stock's SurfaceFlinger, not for the composer3
// interface:
//
//            stock                          composer3 and AOSP's SurfaceFlinger
//   order    red changes fastest            blue changes fastest
//   input    encoded values of the layer    linear light in the layer's gamut
//   output   encoded values of the target   linear light in the layer's gamut
//
// Video decoders also deliver colors outside of the valid range, for example in
// a very blue sky. Stock's SurfaceFlinger cuts them off, AOSP's reads a wrong
// entry of the table for them.
//
// This library takes the place of the functions that read and write the parcels
// and sends several tables, which SurfaceFlinger applies one after another: two
// or three curves that cut the colors off and turn each value into its position
// in stock's table, and stock's table in the right order, with its colors in
// linear light and in the layer's gamut.

#define LOG_TAG "composer_luts_shim"

#include <aidl/android/hardware/graphics/composer3/DisplayCommand.h>
#include <aidl/android/hardware/graphics/composer3/DisplayLuts.h>
#include <cutils/ashmem.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <log/log.h>
#include <sys/mman.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>
#include <vector>

using ::aidl::android::hardware::graphics::common::Dataspace;
using ::aidl::android::hardware::graphics::composer3::DisplayCommand;
using ::aidl::android::hardware::graphics::composer3::DisplayLuts;
using ::aidl::android::hardware::graphics::composer3::LayerLifecycleBatchCommandType;
using ::aidl::android::hardware::graphics::composer3::LutProperties;
using ::aidl::android::hardware::graphics::composer3::Luts;

#define EXPORT __attribute__((visibility("default")))

namespace {

// The functions of the interface library that ours take the place of
constexpr char kDisplayCommandRead[] =
        "_ZN4aidl7android8hardware8graphics9composer314DisplayCommand14readFromParcelEPK7AParcel";
constexpr char kDisplayLutsWrite[] =
        "_ZNK4aidl7android8hardware8graphics9composer311DisplayLuts13writeToParcelEP7AParcel";
constexpr char kLutsWrite[] =
        "_ZNK4aidl7android8hardware8graphics9composer34Luts13writeToParcelEP7AParcel";

constexpr int kRootSize = 512;
constexpr int kCutSize = 1025;
constexpr int kPositionSize = 1024;

// SurfaceFlinger puts all entries of a 3D table into one line of an image, and
// GPUs support images of up to 16384 pixels. Stock's tables have a size of 17.
constexpr int kMaxTableSize = 25;

// One for each video on the screen
constexpr size_t kMaxTranslations = 4;

// Room for the colors that are too bright, compared with the brightest valid one
// in linear light. No code of an SDR video is 6 times as bright. For HLG videos it
// is enough for codes up to twice as high as white, for HDR10 ones 1.4 times.
constexpr float kSdrHeadroom = 8.f;
constexpr float kHdrHeadroom = 256.f;

using Curve = float (*)(float);
using Matrix = float[3][3];

constexpr Matrix kIdentity = {{1.f, 0.f, 0.f}, {0.f, 1.f, 0.f}, {0.f, 0.f, 1.f}};
constexpr Matrix kDisplayP3ToBt709 = {{1.2248164f, -0.2251148f, 0.f},
                                      {-0.0420383f, 1.0421472f, 0.f},
                                      {-0.0196235f, -0.0786357f, 1.0984192f}};
constexpr Matrix kDisplayP3ToBt2020 = {{0.7538326f, 0.1985976f, 0.0475697f},
                                       {0.0457446f, 0.9417767f, 0.0124789f},
                                       {-0.0012104f, 0.0176018f, 0.9836091f}};

float srgbOetf(float x) {
    return x <= 0.0031308f ? x * 12.92f : 1.055f * std::pow(x, 1 / 2.4f) - 0.055f;
}

float srgbEotf(float x) {
    return x <= 0.04045f ? x / 12.92f : std::pow((x + 0.055f) / 1.055f, 2.4f);
}

float pqOetf(float x) {
    const float y = std::pow(x, 0.1593017578125f);
    return std::pow((0.8359375f + 18.8515625f * y) / (1 + 18.6875f * y), 78.84375f);
}

float hlgOetf(float x) {
    return x <= 1 / 12.f ? std::sqrt(3 * x)
                         : 0.17883277f * std::log(12 * x - 0.28466892f) + 0.55991073f;
}

struct Source {
    // SurfaceFlinger multiplies the values with this before it reads a table, so
    // that the brightest value is 1.
    float scale;
    float headroom;
    Curve encode;
    const Matrix& fromDisplayP3;
};

int maskOf(Dataspace dataspace, Dataspace mask) {
    return static_cast<int>(dataspace) & static_cast<int>(mask);
}

// The layers that stock has tables for, as SurfaceFlinger reads them. SDR videos
// come as sRGB instead of SMPTE 170M because of debug.sf.treat_170m_as_sRGB.
std::optional<Source> getSource(Dataspace dataspace) {
    const Matrix* fromDisplayP3;
    switch (static_cast<Dataspace>(maskOf(dataspace, Dataspace::STANDARD_MASK))) {
        case Dataspace::STANDARD_BT709:
        case Dataspace::STANDARD_BT601_625:
        case Dataspace::STANDARD_BT601_625_UNADJUSTED:
        case Dataspace::STANDARD_BT601_525:
        case Dataspace::STANDARD_BT601_525_UNADJUSTED:
            fromDisplayP3 = &kDisplayP3ToBt709;
            break;
        case Dataspace::STANDARD_BT2020:
            fromDisplayP3 = &kDisplayP3ToBt2020;
            break;
        case Dataspace::STANDARD_DCI_P3:
            fromDisplayP3 = &kIdentity;
            break;
        default:
            return std::nullopt;
    }

    switch (static_cast<Dataspace>(maskOf(dataspace, Dataspace::TRANSFER_MASK))) {
        case Dataspace::TRANSFER_SRGB:
            return Source{1.f, kSdrHeadroom, srgbOetf, *fromDisplayP3};
        case Dataspace::TRANSFER_ST2084:
            return Source{0.0203f, kHdrHeadroom, pqOetf, *fromDisplayP3};
        case Dataspace::TRANSFER_HLG:
            return Source{0.2647972f, kHdrHeadroom, hlgOetf, *fromDisplayP3};
        default:
            return std::nullopt;
    }
}

bool isDisplayP3(Dataspace dataspace) {
    return maskOf(dataspace, Dataspace::STANDARD_MASK) ==
                   static_cast<int>(Dataspace::STANDARD_DCI_P3) &&
           maskOf(dataspace, Dataspace::TRANSFER_MASK) ==
                   static_cast<int>(Dataspace::TRANSFER_SRGB);
}

bool isHdr(Dataspace dataspace) {
    const auto source = getSource(dataspace);
    return source && source->headroom == kHdrHeadroom;
}

// The entries of a curve. SurfaceFlinger multiplies a value with the one that it
// finds for it, so an entry is the result divided by the value.
using Gains = std::vector<float>;

// What SurfaceFlinger makes of a value from 0 to 1 with a curve
float apply(const Gains& gains, float x) {
    const float index = x * (gains.size() - 1);
    const size_t from = std::min(static_cast<size_t>(index), gains.size() - 2);
    return x * std::lerp(gains[from], gains[from + 1], index - from);
}

// The curves for one kind of layer, which do not depend on stock's table
struct Curves {
    Source source;
    std::vector<Gains> first;
    // The encoded value that each entry of the last curve stands for
    std::vector<float> encoded;
};

Curves makeCurves(const Source& source) {
    Curves curves{.source = source, .first = {}, .encoded = {}};

    // A square root, because the encoded values change fastest in the dark, but
    // not as steep at 0. It also makes room for the colors that are too bright.
    constexpr float kOffset = 1 / 4096.f;
    Gains root(kRootSize);
    for (int i = 1; i < kRootSize; i++) {
        const float x = static_cast<float>(i) / (kRootSize - 1);
        root[i] = std::sqrt((1 + kOffset) / (x + kOffset)) / source.headroom;
    }
    root[0] = 1.5f * root[1];
    curves.first.push_back(std::move(root));

    // With that much room for HDR videos, the last curve would only have a few
    // entries for the valid colors. So an extra curve cuts the others off first.
    if (source.headroom > kSdrHeadroom) {
        Gains cut(kCutSize, source.headroom);
        for (int i = 1; i < kCutSize; i++) {
            cut[i] = std::min(source.headroom, static_cast<float>(kCutSize - 1) / i);
        }
        curves.first.push_back(std::move(cut));
    }

    // Find the value that becomes the position of each entry. Those that are too
    // bright end up at 1.
    curves.encoded.reserve(kPositionSize);
    for (int i = 0; i < kPositionSize; i++) {
        const float position = static_cast<float>(i) / (kPositionSize - 1);
        float low = 0;
        float high = 1;
        for (int step = 0; step < 32; step++) {
            const float middle = (low + high) / 2;
            float result = middle;
            for (const auto& gains : curves.first) {
                result = apply(gains, result);
            }
            (result < position ? low : high) = middle;
        }
        curves.encoded.push_back(std::min(source.encode(high), 1.f));
    }
    return curves;
}

// The same as srgbEotf(), but fast enough for a table that changes every frame
float decode(float x) {
    constexpr int kSize = 4096;
    static const auto kValues = [] {
        std::array<float, kSize + 1> values;
        for (int i = 0; i <= kSize; i++) {
            values[i] = srgbEotf(static_cast<float>(i) / kSize);
        }
        return values;
    }();
    const float index = x > 0 ? std::min(x, 1.f) * kSize : 0;
    const int from = std::min(static_cast<int>(index), kSize - 1);
    return std::lerp(kValues[from], kValues[from + 1], index - from);
}

// Stock's table: all red, then all green, then all blue values
class StockTable {
  public:
    StockTable(int size, const float* values) : mSize(size), mValues(values) {}

    // The position in the table for each entry of the last curve, from 0 to 1.
    // Between two entries of the table, stock interpolates the encoded colors and
    // SurfaceFlinger the decoded ones. This makes up for it on the gray line. The
    // first entry stays 0, which cuts off the values below 0.
    Gains getPositions(const std::vector<float>& encoded) const {
        const int next = 1 + mSize + mSize * mSize;
        Gains gains(encoded.size());
        for (size_t i = 1; i < encoded.size(); i++) {
            const float index = encoded[i] * (mSize - 1);
            const int from = std::min(static_cast<int>(index), mSize - 2);
            float fraction = index - from;
            float part = 0;
            float whole = 0;
            for (int channel = 0; channel < 3; channel++) {
                const float* gray = mValues + channel * mSize * mSize * mSize + from * next;
                part += decode(std::lerp(gray[0], gray[next], fraction)) - decode(gray[0]);
                whole += decode(gray[next]) - decode(gray[0]);
            }
            if (whole > 1e-6f) {
                fraction = std::clamp(part / whole, 0.f, 1.f);
            }
            gains[i] = (from + fraction) / (mSize - 1) * (encoded.size() - 1) / i;
        }
        return gains;
    }

    // The colors in linear light, with blue changing fastest
    std::vector<float> getColors(const Matrix& fromDisplayP3) const {
        const int count = mSize * mSize * mSize;
        std::vector<float> colors(3 * count);
        int to = 0;
        for (int r = 0; r < mSize; r++) {
            for (int g = 0; g < mSize; g++) {
                for (int b = 0; b < mSize; b++, to++) {
                    const float* color = mValues + (b * mSize + g) * mSize + r;
                    const float red = decode(color[0]);
                    const float green = decode(color[count]);
                    const float blue = decode(color[2 * count]);
                    for (int channel = 0; channel < 3; channel++) {
                        const auto& row = fromDisplayP3[channel];
                        colors[channel * count + to] =
                                row[0] * red + row[1] * green + row[2] * blue;
                    }
                }
            }
        }
        return colors;
    }

  private:
    const int mSize;
    const float* const mValues;
};

// Whether an SDR table gives the same colors as those that go into it, so that it
// only converts them to the target's gamut
bool isPlainConversion(int size, const std::vector<float>& colors) {
    constexpr float kTolerance = 2 / 255.f;
    const int count = size * size * size;
    for (int i = 0; i < count; i++) {
        const int entry[] = {i / (size * size), i / size % size, i % size};
        for (int channel = 0; channel < 3; channel++) {
            const float before = static_cast<float>(entry[channel]) / (size - 1);
            const float after = srgbOetf(std::max(colors[channel * count + i], 0.f));
            if (std::abs(after - before) > kTolerance) {
                return false;
            }
        }
    }
    return true;
}

class Tables {
  public:
    // SurfaceFlinger multiplies the values with the scale again before the next
    // table, which makes up for it.
    void addCurve(const Gains& gains, float scale) {
        add(LutProperties::Dimension::ONE_D, gains.size());
        for (const float gain : gains) {
            mValues.push_back(gain / scale);
        }
    }

    // The last table
    void addColors(int size, const std::vector<float>& colors) {
        add(LutProperties::Dimension::THREE_D, size);
        mValues.insert(mValues.end(), colors.begin(), colors.end());
    }

    Luts share() {
        const size_t size = mValues.size() * sizeof(float);
        ndk::ScopedFileDescriptor fd(ashmem_create_region("display_luts", size));
        void* data = fd.get() < 0
                             ? MAP_FAILED
                             : mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd.get(), 0);
        if (data == MAP_FAILED) {
            ALOGE("Failed to create a table: %s", strerror(errno));
            return {};
        }
        memcpy(data, mValues.data(), size);
        munmap(data, size);

        Luts luts;
        luts.pfd = std::move(fd);
        luts.offsets = std::move(mOffsets);
        luts.lutProperties = std::move(mProperties);
        return luts;
    }

  private:
    void add(LutProperties::Dimension dimension, int size) {
        mOffsets.push_back(mValues.size());
        mProperties.push_back({.dimension = dimension,
                               .size = size,
                               .samplingKeys = {LutProperties::SamplingKey::RGB}});
    }

    std::vector<float> mValues;
    std::vector<int32_t> mOffsets;
    std::vector<LutProperties> mProperties;
};

struct Display {
    Dataspace target = Dataspace::UNKNOWN;
    std::map<int64_t, Dataspace> layers;
};

struct Translation {
    Dataspace source;
    std::vector<float> table;
    Luts luts;
};

std::mutex gLock;
std::map<int64_t, Display> gDisplays;
std::map<Dataspace, Curves> gCurves;
std::vector<Translation> gTranslations;

// SurfaceFlinger sends the dataspace of a layer only when it changes.
void rememberDataspaces(const DisplayCommand& command) {
    std::lock_guard<std::mutex> lock(gLock);
    Display& display = gDisplays[command.display];
    if (command.clientTarget) {
        display.target = command.clientTarget->dataspace;
    }
    for (const auto& layer : command.layers) {
        if (layer.layerLifecycleBatchCommandType != LayerLifecycleBatchCommandType::MODIFY) {
            display.layers.erase(layer.layer);
        }
        if (layer.dataspace) {
            display.layers[layer.layer] = layer.dataspace->dataspace;
        }
    }
}

// Returns stock's table, or nothing if it is not of the kind that we know.
std::vector<float> readTable(const Luts& luts) {
    if (luts.pfd.get() < 0 || !luts.offsets || luts.offsets->size() != 1 ||
        luts.lutProperties.size() != 1 ||
        luts.lutProperties[0].dimension != LutProperties::Dimension::THREE_D) {
        return {};
    }

    const int size = luts.lutProperties[0].size;
    const int offset = luts.offsets->front();
    if (size < 2 || size > kMaxTableSize || offset < 0) {
        return {};
    }
    const size_t end = static_cast<size_t>(offset) + 3 * size * size * size;
    const int regionSize = ashmem_get_size_region(luts.pfd.get());
    if (regionSize < 0 || end * sizeof(float) > static_cast<size_t>(regionSize)) {
        return {};
    }

    void* data = mmap(nullptr, regionSize, PROT_READ, MAP_SHARED, luts.pfd.get(), 0);
    if (data == MAP_FAILED) {
        return {};
    }
    const float* values = static_cast<const float*>(data);
    std::vector<float> table(values + offset, values + end);
    munmap(data, regionSize);
    return table;
}

// Without tables, SurfaceFlinger converts the layer's colors on its own.
Luts translate(const Luts& luts, Dataspace dataspace) {
    std::vector<float> table = readTable(luts);
    if (table.empty()) {
        return {};
    }

    // The HAL sends the table again for every frame. It stays the same for SDR
    // videos, but changes all the time for HDR ones.
    auto translation = std::find_if(
            gTranslations.begin(), gTranslations.end(),
            [&](const Translation& t) { return t.source == dataspace && t.table == table; });
    if (translation == gTranslations.end()) {
        auto curves = gCurves.find(dataspace);
        if (curves == gCurves.end()) {
            const auto source = getSource(dataspace);
            if (!source) {
                return {};
            }
            ALOGI("Translating color tables for dataspace 0x%x", static_cast<int>(dataspace));
            curves = gCurves.emplace(dataspace, makeCurves(*source)).first;
        }

        const auto& [source, first, encoded] = curves->second;
        const int size = luts.lutProperties[0].size;
        const StockTable stock(size, table.data());
        const std::vector<float> colors = stock.getColors(source.fromDisplayP3);
        Luts chain;
        // SurfaceFlinger is faster without the table of Creator mode
        if (isHdr(dataspace) || !isPlainConversion(size, colors)) {
            Tables tables;
            for (const auto& gains : first) {
                tables.addCurve(gains, source.scale);
            }
            tables.addCurve(stock.getPositions(encoded), source.scale);
            tables.addColors(size, colors);
            chain = tables.share();
            if (chain.pfd.get() < 0) {
                return {};
            }
        }

        if (gTranslations.size() == kMaxTranslations) {
            gTranslations.erase(gTranslations.begin());
        }
        gTranslations.push_back({dataspace, std::move(table), std::move(chain)});
        translation = std::prev(gTranslations.end());
    }

    if (translation->luts.pfd.get() < 0) {
        return {};
    }
    Luts copy;
    copy.pfd.set(fcntl(translation->luts.pfd.get(), F_DUPFD_CLOEXEC, 0));
    copy.offsets = translation->luts.offsets;
    copy.lutProperties = translation->luts.lutProperties;
    return copy;
}

Luts translateForLayer(int64_t displayId, int64_t layerId, const Luts& luts) {
    std::lock_guard<std::mutex> lock(gLock);
    const Display& display = gDisplays[displayId];
    const auto layer = display.layers.find(layerId);
    if (layer == display.layers.end() || !isDisplayP3(display.target)) {
        return {};
    }
    return translate(luts, layer->second);
}

// SurfaceFlinger asks for the tables of the HDR layers in a screenshot, but only
// sends their buffers. All HDR layers on the screen have to be of the same kind,
// so that it is clear which one the table is for.
Luts translateForScreenshot(const Luts& luts) {
    std::lock_guard<std::mutex> lock(gLock);
    std::optional<Dataspace> dataspace;
    for (const auto& [displayId, display] : gDisplays) {
        for (const auto& [layerId, other] : display.layers) {
            if (!isHdr(other) || other == dataspace) {
                continue;
            }
            if (dataspace || !isDisplayP3(display.target)) {
                return {};
            }
            dataspace = other;
        }
    }
    return dataspace ? translate(luts, *dataspace) : Luts();
}

template <typename Function>
Function* getOriginal(const char* symbol) {
    void* function = dlsym(RTLD_NEXT, symbol);
    LOG_ALWAYS_FATAL_IF(function == nullptr, "%s not found: %s", symbol, dlerror());
    return reinterpret_cast<Function*>(function);
}

thread_local bool tIsTranslated = false;

}  // namespace

namespace aidl::android::hardware::graphics::composer3 {

EXPORT binder_status_t DisplayCommand::readFromParcel(const AParcel* parcel) {
    static const auto original =
            getOriginal<binder_status_t(DisplayCommand*, const AParcel*)>(kDisplayCommandRead);
    const binder_status_t status = original(this, parcel);
    if (status == STATUS_OK) {
        rememberDataspaces(*this);
    }
    return status;
}

EXPORT binder_status_t DisplayLuts::writeToParcel(AParcel* parcel) const {
    static const auto original =
            getOriginal<binder_status_t(const DisplayLuts*, AParcel*)>(kDisplayLutsWrite);
    DisplayLuts translated;
    translated.display = display;
    for (const auto& layerLut : layerLuts) {
        translated.layerLuts.push_back(
                {.layer = layerLut.layer,
                 .luts = translateForLayer(display, layerLut.layer, layerLut.luts)});
    }

    tIsTranslated = true;
    const binder_status_t status = original(&translated, parcel);
    tIsTranslated = false;
    return status;
}

// Also writes the result of getLuts(), the tables for screenshots
EXPORT binder_status_t Luts::writeToParcel(AParcel* parcel) const {
    static const auto original = getOriginal<binder_status_t(const Luts*, AParcel*)>(kLutsWrite);
    if (tIsTranslated) {
        return original(this, parcel);
    }
    const Luts translated = translateForScreenshot(*this);
    return original(&translated, parcel);
}

}  // namespace aidl::android::hardware::graphics::composer3
