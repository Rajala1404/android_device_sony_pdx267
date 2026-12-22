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
// This library takes the place of the functions that read and write the parcels
// and sends several tables, which SurfaceFlinger applies one after another: a
// curve that encodes the layer's values, stock's table in the right order, a
// curve that decodes the result, and a table that works as a matrix from the
// target's gamut to the layer's.

#define LOG_TAG "composer_luts_shim"

#include <aidl/android/hardware/graphics/composer3/DisplayCommand.h>
#include <aidl/android/hardware/graphics/composer3/DisplayLuts.h>
#include <cutils/ashmem.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <log/log.h>
#include <sys/mman.h>

#include <algorithm>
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

constexpr int kCurveSize = 4096;

// SurfaceFlinger puts all entries of a 3D table into one line of an image, and
// GPUs support images of up to 16384 pixels. Stock's tables have a size of 17.
constexpr int kMaxTableSize = 25;

// One for each video on the screen
constexpr size_t kMaxTranslations = 4;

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

// The HDR curves are too steep at the dark end for one table, so they take two
// steps. The first is like a square root, but not steep at 0.
constexpr float kRootOffset = 1.f / kCurveSize;

float toRoot(float x) {
    return x / std::sqrt(x + kRootOffset);
}

float fromRoot(float x) {
    return x * (x + std::sqrt(x * x + 4 * kRootOffset)) / 2;
}

float pqOetfOfRoot(float x) {
    return pqOetf(fromRoot(x));
}

float hlgOetfOfRoot(float x) {
    return hlgOetf(fromRoot(x));
}

struct Source {
    // SurfaceFlinger multiplies the values with this before it reads a table, so
    // that the brightest value is 1.
    float scale;
    std::vector<Curve> encode;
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
            return Source{1.f, {srgbOetf}, *fromDisplayP3};
        case Dataspace::TRANSFER_ST2084:
            return Source{0.0203f, {toRoot, pqOetfOfRoot}, *fromDisplayP3};
        case Dataspace::TRANSFER_HLG:
            return Source{0.2647972f, {toRoot, hlgOetfOfRoot}, *fromDisplayP3};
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

class Tables {
  public:
    explicit Tables(float scale) : mScale(scale) {}

    // SurfaceFlinger multiplies each channel with the value that it finds for it.
    void addCurve(Curve curve) {
        constexpr float step = 1.f / (kCurveSize - 1);
        const auto gain = [curve](float x) { return curve(x) / x; };
        add(LutProperties::Dimension::ONE_D, kCurveSize);
        // There is none for 0. This is right in the middle of the first step.
        mValues.push_back((2 * gain(step / 2) - gain(step)) / mScale);
        for (int i = 1; i < kCurveSize; i++) {
            mValues.push_back(gain(i * step) / mScale);
        }
    }

    // Stock's table, with the channels one after another like in composer3
    void addTable(int size, const float* table) {
        add(LutProperties::Dimension::THREE_D, size);
        for (int channel = 0; channel < 3; channel++) {
            for (int r = 0; r < size; r++) {
                for (int g = 0; g < size; g++) {
                    for (int b = 0; b < size; b++) {
                        const int index = ((channel * size + b) * size + g) * size + r;
                        mValues.push_back(table[index] / mScale);
                    }
                }
            }
        }
    }

    // Interpolation between the corners of the color cube is a matrix. As the last
    // table, it is not followed by another scaling.
    void addMatrix(const Matrix& matrix) {
        add(LutProperties::Dimension::THREE_D, 2);
        for (const auto& row : matrix) {
            for (int corner = 0; corner < 8; corner++) {
                mValues.push_back((corner & 4 ? row[0] : 0) + (corner & 2 ? row[1] : 0) +
                                  (corner & 1 ? row[2] : 0));
            }
        }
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

    const float mScale;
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
Luts translate(int64_t displayId, int64_t layerId, const Luts& luts) {
    std::vector<float> table = readTable(luts);
    if (table.empty()) {
        return {};
    }

    std::lock_guard<std::mutex> lock(gLock);
    const Display& display = gDisplays[displayId];
    const auto layer = display.layers.find(layerId);
    if (layer == display.layers.end() || !isDisplayP3(display.target)) {
        return {};
    }

    // The HAL sends the table again for every frame.
    auto translation = std::find_if(
            gTranslations.begin(), gTranslations.end(),
            [&](const Translation& t) { return t.source == layer->second && t.table == table; });
    if (translation == gTranslations.end()) {
        const auto source = getSource(layer->second);
        if (!source) {
            return {};
        }
        ALOGI("Translating the color table of layer %lld, dataspace 0x%x",
              static_cast<long long>(layerId), static_cast<int>(layer->second));

        Tables tables(source->scale);
        for (const Curve curve : source->encode) {
            tables.addCurve(curve);
        }
        tables.addTable(luts.lutProperties[0].size, table.data());
        tables.addCurve(srgbEotf);
        tables.addMatrix(source->fromDisplayP3);

        Luts chain = tables.share();
        if (chain.pfd.get() < 0) {
            return {};
        }

        if (gTranslations.size() == kMaxTranslations) {
            gTranslations.erase(gTranslations.begin());
        }
        gTranslations.push_back({layer->second, std::move(table), std::move(chain)});
        translation = std::prev(gTranslations.end());
    }

    Luts copy;
    copy.pfd.set(fcntl(translation->luts.pfd.get(), F_DUPFD_CLOEXEC, 0));
    copy.offsets = translation->luts.offsets;
    copy.lutProperties = translation->luts.lutProperties;
    return copy;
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
        translated.layerLuts.push_back({.layer = layerLut.layer,
                                        .luts = translate(display, layerLut.layer, layerLut.luts)});
    }

    tIsTranslated = true;
    const binder_status_t status = original(&translated, parcel);
    tIsTranslated = false;
    return status;
}

// Also writes the result of getLuts(), the tables for screenshots of HDR layers.
// That does not tell the dataspace of the layer, so SurfaceFlinger gets none.
EXPORT binder_status_t Luts::writeToParcel(AParcel* parcel) const {
    static const auto original = getOriginal<binder_status_t(const Luts*, AParcel*)>(kLutsWrite);
    static const Luts none;
    return original(tIsTranslated ? this : &none, parcel);
}

}  // namespace aidl::android::hardware::graphics::composer3
