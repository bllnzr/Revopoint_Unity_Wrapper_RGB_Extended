#include "RevopointDepthPlugin.h"

#include <vector>
#include <string>
#include <sstream>
#include <mutex>
#include <memory>
#include <cstring>

#include "hpp/System.hpp"
#include "hpp/Camera.hpp"
#include "hpp/Frame.hpp"
#include "hpp/Types.hpp"

struct RP_Device {
    cs::ISystemPtr system;
    cs::ICameraPtr cam;

    cs::CameraInfo info{};

    cs::StreamInfo depthStream{};
    bool hasDepthStream = false;
    bool depthStarted = false;

    cs::StreamInfo rgbStream{};
    bool hasRGBStream = false;
    bool rgbStarted = false;

    float depthScale = 1.0f;

    bool hasDepthCalib = false;
    Intrinsics depthIntr{};
    Distort depthDist{};

    bool hasRGBCalib = false;
    Intrinsics rgbIntr{};
    Distort rgbDist{};

    std::mutex m;
};

static cs::ISystemPtr g_system;

static int pickDepthStream(cs::ICameraPtr cam, cs::StreamInfo& out)
{
    std::vector<cs::StreamInfo> infos;
    auto ret = cam->getStreamInfos(cs::STREAM_TYPE_DEPTH, infos);
    if (ret != cs::SUCCESS || infos.empty()) return -10;

    auto chooseBest = [&](cs::STREAM_FORMAT fmt) -> bool {
        bool found = false;
        cs::StreamInfo best{};
        best.fps = -1.0f;
        for (const auto& s : infos) {
            if (s.format == fmt && s.fps > best.fps) {
                best = s;
                found = true;
            }
        }
        if (found) out = best;
        return found;
    };

    if (chooseBest(cs::STREAM_FORMAT_Z16)) return 0;
    if (chooseBest(cs::STREAM_FORMAT_Z16Y8Y8)) return 0;

    // Fallback retained from the original wrapper.
    cs::StreamInfo best = infos[0];
    for (const auto& s : infos) {
        if (s.fps > best.fps) best = s;
    }
    out = best;
    return 0;
}

// We deliberately choose only formats that can be converted to packed RGB24
// without adding another decoder dependency to this tiny Unity bridge.
static int pickRGBStream(cs::ICameraPtr cam, cs::StreamInfo& out)
{
    std::vector<cs::StreamInfo> infos;
    auto ret = cam->getStreamInfos(STREAM_TYPE_RGB, infos);
    if (ret != cs::SUCCESS || infos.empty()) return -10;

    auto chooseBest = [&](cs::STREAM_FORMAT fmt) -> bool {
        bool found = false;
        cs::StreamInfo best{};
        best.fps = -1.0f;
        for (const auto& s : infos) {
            if (s.format == fmt && s.fps > best.fps) {
                best = s;
                found = true;
            }
        }
        if (found) out = best;
        return found;
    };

    if (chooseBest(STREAM_FORMAT_RGB8)) return 0;
    if (chooseBest(STREAM_FORMAT_RGBA)) return 0;

    // The SDK also knows MJPG/H264, but getData() returns compressed bytes for
    // those stream formats. Do not pretend compressed bytes are RGB pixels.
    return -11;
}

static void writeStreamInfo(const cs::StreamInfo& src, RP_StreamInfo* dst)
{
    dst->width = src.width;
    dst->height = src.height;
    dst->fps = src.fps;
    dst->streamFormat = static_cast<int32_t>(src.format);
}

extern "C" {

    RP_EXPORT int RP_Init()
    {
        try {
            if (!g_system) {
                g_system = cs::getSystemPtr();
                if (!g_system) return -1;
            }
            return 0;
        }
        catch (...) {
            return -2;
        }
    }

    RP_EXPORT void RP_Shutdown()
    {
        g_system.reset();
    }

    RP_EXPORT int RP_ListCameras(char* outJson, int outJsonBytes)
    {
        if (!outJson || outJsonBytes <= 2) return -1;
        if (!g_system) {
            int r = RP_Init();
            if (r != 0) return r;
        }

        std::vector<cs::CameraInfo> cams;
        auto ret = g_system->queryCameras(cams, 0);
        if (ret != cs::SUCCESS) return -2;

        std::ostringstream oss;
        oss << "[";
        for (size_t i = 0; i < cams.size(); ++i) {
            const auto& c = cams[i];
            if (i) oss << ",";
            oss << "{"
                << "\"name\":\"" << c.name << "\","
                << "\"serial\":\"" << c.serial << "\","
                << "\"uniqueId\":\"" << c.uniqueId << "\","
                << "\"firmwareVersion\":\"" << c.firmwareVersion << "\","
                << "\"algorithmVersion\":\"" << c.algorithmVersion << "\""
                << "}";
        }
        oss << "]";

        const std::string s = oss.str();
        if (static_cast<int>(s.size()) + 1 > outJsonBytes) return -3;

        std::memcpy(outJson, s.c_str(), s.size() + 1);
        return static_cast<int>(s.size());
    }

    RP_EXPORT RP_Handle RP_Open(const char* serial)
    {
        if (!g_system) {
            int r = RP_Init();
            if (r != 0) return nullptr;
        }

        auto dev = std::make_unique<RP_Device>();
        dev->system = g_system;
        dev->cam = g_system->getCameraPtr();
        if (!dev->cam) return nullptr;

        std::vector<cs::CameraInfo> cams;
        auto ret = g_system->queryCameras(cams, 0);
        if (ret != cs::SUCCESS || cams.empty()) return nullptr;

        cs::CameraInfo chosen = cams[0];
        if (serial && serial[0]) {
            bool found = false;
            for (const auto& c : cams) {
                if (std::string(c.serial) == std::string(serial)) {
                    chosen = c;
                    found = true;
                    break;
                }
            }
            if (!found) return nullptr;
        }

        ret = dev->cam->connect(chosen);
        if (ret != cs::SUCCESS) return nullptr;

        dev->info = chosen;

        cs::PropertyExtension pe{};
        if (dev->cam->getPropertyExtension(cs::PROPERTY_EXT_DEPTH_SCALE, pe) == cs::SUCCESS) {
            dev->depthScale = pe.depthScale;
        }

        if (pickDepthStream(dev->cam, dev->depthStream) != 0) {
            dev->cam->disconnect();
            return nullptr;
        }
        dev->hasDepthStream = true;

        if (pickRGBStream(dev->cam, dev->rgbStream) == 0) {
            dev->hasRGBStream = true;
        }

        {
            Intrinsics intr{};
            Distort dist{};
            auto r1 = dev->cam->getIntrinsics(cs::STREAM_TYPE_DEPTH, intr);
            auto r2 = dev->cam->getDistort(cs::STREAM_TYPE_DEPTH, dist);
            if (r1 == cs::SUCCESS) {
                dev->depthIntr = intr;
                dev->hasDepthCalib = true;
            }
            if (r2 == cs::SUCCESS) {
                dev->depthDist = dist;
            }
        }

        if (dev->hasRGBStream) {
            Intrinsics intr{};
            Distort dist{};
            auto r1 = dev->cam->getIntrinsics(STREAM_TYPE_RGB, intr);
            auto r2 = dev->cam->getDistort(STREAM_TYPE_RGB, dist);
            if (r1 == cs::SUCCESS) {
                dev->rgbIntr = intr;
                dev->hasRGBCalib = true;
            }
            if (r2 == cs::SUCCESS) {
                dev->rgbDist = dist;
            }
        }

        return reinterpret_cast<RP_Handle>(dev.release());
    }

    RP_EXPORT void RP_Close(RP_Handle h)
    {
        if (!h) return;
        auto* dev = reinterpret_cast<RP_Device*>(h);

        if (dev->cam) {
            std::lock_guard<std::mutex> lock(dev->m);

            if (dev->rgbStarted) {
                dev->cam->stopStream(STREAM_TYPE_RGB);
                dev->rgbStarted = false;
            }

            if (dev->depthStarted) {
                dev->cam->stopStream(cs::STREAM_TYPE_DEPTH);
                dev->depthStarted = false;
            }
        }

        if (dev->cam) {
            dev->cam->disconnect();
            dev->cam.reset();
        }

        delete dev;
    }

    RP_EXPORT int RP_GetDepthStreamInfo(RP_Handle h, RP_StreamInfo* outInfo)
    {
        if (!h || !outInfo) return -1;
        auto* dev = reinterpret_cast<RP_Device*>(h);
        if (!dev->hasDepthStream) return -2;
        writeStreamInfo(dev->depthStream, outInfo);
        return 0;
    }

    RP_EXPORT int RP_GetRGBStreamInfo(RP_Handle h, RP_StreamInfo* outInfo)
    {
        if (!h || !outInfo) return -1;
        auto* dev = reinterpret_cast<RP_Device*>(h);
        if (!dev->hasRGBStream) return -2;
        writeStreamInfo(dev->rgbStream, outInfo);
        return 0;
    }

    RP_EXPORT int RP_HasRGB(RP_Handle h)
    {
        if (!h) return -1;
        auto* dev = reinterpret_cast<RP_Device*>(h);
        return dev->hasRGBStream ? 1 : 0;
    }

    RP_EXPORT int RP_StartDepth(RP_Handle h)
    {
        if (!h) return -1;
        auto* dev = reinterpret_cast<RP_Device*>(h);
        std::lock_guard<std::mutex> lock(dev->m);

        if (dev->depthStarted) return 0;
        if (!dev->hasDepthStream) return -2;

        auto ret = dev->cam->startStream(cs::STREAM_TYPE_DEPTH, dev->depthStream, nullptr, dev);
        if (ret != cs::SUCCESS) return -3;

        dev->depthStarted = true;
        return 0;
    }

    RP_EXPORT void RP_StopDepth(RP_Handle h)
    {
        if (!h) return;
        auto* dev = reinterpret_cast<RP_Device*>(h);
        std::lock_guard<std::mutex> lock(dev->m);

        if (!dev->depthStarted) return;
        dev->cam->stopStream(cs::STREAM_TYPE_DEPTH);
        dev->depthStarted = false;
    }

    RP_EXPORT int RP_GetLatestDepthU16(
        RP_Handle h,
        RP_FrameDesc* outDesc,
        uint16_t* outPixels,
        int outPixelsCount)
    {
        if (!h || !outDesc || !outPixels) return -1;
        auto* dev = reinterpret_cast<RP_Device*>(h);

        cs::IFramePtr frame;
        auto ret = dev->cam->getFrame(cs::STREAM_TYPE_DEPTH, frame, 0);
        if (ret == cs::ERROR_FRAME_TIMEOUT) return 0;
        if (ret != cs::SUCCESS) return -2;
        if (!frame || frame->empty()) return 0;

        const int w = frame->getWidth();
        const int hgt = frame->getHeight();
        const int needed = w * hgt;
        if (needed <= 0) return -3;

        const auto fmt = frame->getFormat();

        // Fill metadata even when the caller buffer is too small. This also fixes
        // the original wrapper's inability to recover from a >640x480 first frame.
        outDesc->width = w;
        outDesc->height = hgt;
        outDesc->strideBytes = w * static_cast<int>(sizeof(uint16_t));
        outDesc->streamFormat = static_cast<int32_t>(fmt);
        outDesc->depthScale = dev->depthScale;
        outDesc->timestampMs = frame->getTimeStamp();

        if (outPixelsCount < needed) return -4;

        const char* depthPtr = nullptr;
        if (fmt == cs::STREAM_FORMAT_Z16) {
            depthPtr = frame->getData();
        }
        else {
            depthPtr = frame->getData(cs::FRAME_DATA_FORMAT_Z16);
        }
        if (!depthPtr) return -5;

        std::memcpy(outPixels, depthPtr, needed * sizeof(uint16_t));
        return needed;
    }

    RP_EXPORT int RP_StartRGB(RP_Handle h)
    {
        if (!h) return -1;
        auto* dev = reinterpret_cast<RP_Device*>(h);
        std::lock_guard<std::mutex> lock(dev->m);

        if (dev->rgbStarted) return 0;
        if (!dev->hasRGBStream) return -2;

        auto ret = dev->cam->startStream(STREAM_TYPE_RGB, dev->rgbStream, nullptr, dev);
        if (ret != cs::SUCCESS) return -3;

        dev->rgbStarted = true;
        return 0;
    }

    RP_EXPORT void RP_StopRGB(RP_Handle h)
    {
        if (!h) return;
        auto* dev = reinterpret_cast<RP_Device*>(h);
        std::lock_guard<std::mutex> lock(dev->m);

        if (!dev->rgbStarted) return;
        dev->cam->stopStream(STREAM_TYPE_RGB);
        dev->rgbStarted = false;
    }

    RP_EXPORT int RP_GetLatestRGB8(
        RP_Handle h,
        RP_FrameDesc* outDesc,
        uint8_t* outPixels,
        int outBytes)
    {
        if (!h || !outDesc || !outPixels) return -1;
        auto* dev = reinterpret_cast<RP_Device*>(h);
        if (!dev->hasRGBStream) return -2;

        cs::IFramePtr frame;
        auto ret = dev->cam->getFrame(STREAM_TYPE_RGB, frame, 0);
        if (ret == cs::ERROR_FRAME_TIMEOUT) return 0;
        if (ret != cs::SUCCESS) return -3;
        if (!frame || frame->empty()) return 0;

        const int w = frame->getWidth();
        const int hgt = frame->getHeight();
        const int needed = w * hgt * 3;
        if (needed <= 0) return -4;

        const auto fmt = frame->getFormat();

        outDesc->width = w;
        outDesc->height = hgt;
        outDesc->strideBytes = w * 3;
        outDesc->streamFormat = static_cast<int32_t>(fmt);
        outDesc->depthScale = 0.0f;
        outDesc->timestampMs = frame->getTimeStamp();

        if (outBytes < needed) return -5;

        const char* src = frame->getData();
        if (!src) return -6;

        if (fmt == STREAM_FORMAT_RGB8) {
            if (frame->getSize() < needed) return -8;
            std::memcpy(outPixels, src, needed);
            return needed;
        }

        if (fmt == STREAM_FORMAT_RGBA) {
            const int rgbaNeeded = w * hgt * 4;
            if (frame->getSize() < rgbaNeeded) return -8;
            const uint8_t* rgba = reinterpret_cast<const uint8_t*>(src);
            for (int i = 0, j = 0; i < w * hgt; ++i, j += 3) {
                const int k = i * 4;
                outPixels[j + 0] = rgba[k + 0];
                outPixels[j + 1] = rgba[k + 1];
                outPixels[j + 2] = rgba[k + 2];
            }
            return needed;
        }

        // Should never happen because pickRGBStream only selects RGB8/RGBA.
        return -7;
    }

    RP_EXPORT int RP_GetDepthCalibration(RP_Handle h, RP_DepthCalibration* outCalib)
    {
        if (!h || !outCalib) return -1;
        auto* dev = reinterpret_cast<RP_Device*>(h);

        Intrinsics intr{};
        Distort dist{};
        auto r1 = dev->cam->getIntrinsics(cs::STREAM_TYPE_DEPTH, intr);
        auto r2 = dev->cam->getDistort(cs::STREAM_TYPE_DEPTH, dist);

        if (r1 != cs::SUCCESS) {
            if (!dev->hasDepthCalib) return -2;
            intr = dev->depthIntr;
        }
        else {
            dev->depthIntr = intr;
            dev->hasDepthCalib = true;
        }

        if (r2 == cs::SUCCESS) {
            dev->depthDist = dist;
        }
        else {
            std::memset(&dist, 0, sizeof(dist));
        }

        outCalib->width = intr.width;
        outCalib->height = intr.height;
        outCalib->fx = intr.fx;
        outCalib->fy = intr.fy;
        outCalib->cx = intr.cx;
        outCalib->cy = intr.cy;
        outCalib->k1 = dist.k1;
        outCalib->k2 = dist.k2;
        outCalib->k3 = dist.k3;
        outCalib->k4 = dist.k4;
        outCalib->k5 = dist.k5;
        outCalib->depthScale = dev->depthScale;
        return 0;
    }

    RP_EXPORT int RP_GetRGBCalibration(RP_Handle h, RP_RGBCalibration* outCalib)
    {
        if (!h || !outCalib) return -1;
        auto* dev = reinterpret_cast<RP_Device*>(h);
        if (!dev->hasRGBStream) return -2;

        Intrinsics intr{};
        Distort dist{};
        auto r1 = dev->cam->getIntrinsics(STREAM_TYPE_RGB, intr);
        auto r2 = dev->cam->getDistort(STREAM_TYPE_RGB, dist);

        if (r1 != cs::SUCCESS) {
            if (!dev->hasRGBCalib) return -3;
            intr = dev->rgbIntr;
        }
        else {
            dev->rgbIntr = intr;
            dev->hasRGBCalib = true;
        }

        if (r2 == cs::SUCCESS) {
            dev->rgbDist = dist;
        }
        else {
            std::memset(&dist, 0, sizeof(dist));
        }

        outCalib->width = intr.width;
        outCalib->height = intr.height;
        outCalib->fx = intr.fx;
        outCalib->fy = intr.fy;
        outCalib->cx = intr.cx;
        outCalib->cy = intr.cy;
        outCalib->k1 = dist.k1;
        outCalib->k2 = dist.k2;
        outCalib->k3 = dist.k3;
        outCalib->k4 = dist.k4;
        outCalib->k5 = dist.k5;
        return 0;
    }

    RP_EXPORT int RP_GetDepthToRGBExtrinsics(
        RP_Handle h,
        RP_DepthToRGBExtrinsics* outExtrinsics)
    {
        if (!h || !outExtrinsics) return -1;
        auto* dev = reinterpret_cast<RP_Device*>(h);
        if (!dev->hasRGBStream) return -2;

        Extrinsics ex{};
        auto ret = dev->cam->getExtrinsics(ex);
        if (ret != cs::SUCCESS) return -3;

        // Vendor array is column-major. Expose conventional logical row/column
        // fields so callers can construct a matrix without transposition guessing.
        outExtrinsics->r00 = ex.rotation[0];
        outExtrinsics->r01 = ex.rotation[3];
        outExtrinsics->r02 = ex.rotation[6];
        outExtrinsics->r10 = ex.rotation[1];
        outExtrinsics->r11 = ex.rotation[4];
        outExtrinsics->r12 = ex.rotation[7];
        outExtrinsics->r20 = ex.rotation[2];
        outExtrinsics->r21 = ex.rotation[5];
        outExtrinsics->r22 = ex.rotation[8];
        outExtrinsics->tx = ex.translation[0];
        outExtrinsics->ty = ex.translation[1];
        outExtrinsics->tz = ex.translation[2];
        return 0;
    }
}
