#pragma once
#include <stdint.h>

#ifdef _WIN32
#define RP_EXPORT __declspec(dllexport)
#else
#define RP_EXPORT __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

    typedef void* RP_Handle;

    typedef struct RP_FrameDesc {
        int32_t width;
        int32_t height;
        int32_t strideBytes;
        int32_t streamFormat;    // cs::STREAM_FORMAT enum value
        float   depthScale;      // depth only; 0 for RGB
        double  timestampMs;     // IFrame::getTimeStamp()
    } RP_FrameDesc;

    typedef struct RP_StreamInfo {
        int32_t width;
        int32_t height;
        float   fps;
        int32_t streamFormat;    // cs::STREAM_FORMAT enum value
    } RP_StreamInfo;

    // Kept ABI-compatible with the original wrapper.
    typedef struct RP_DepthCalibration {
        int32_t width;
        int32_t height;
        float fx, fy;
        float cx, cy;
        float k1, k2, k3, k4, k5;
        float depthScale;
    } RP_DepthCalibration;

    typedef struct RP_RGBCalibration {
        int32_t width;
        int32_t height;
        float fx, fy;
        float cx, cy;
        float k1, k2, k3, k4, k5;
    } RP_RGBCalibration;

    // Logical row-major rotation matrix plus translation.
    // The vendor SDK stores the source rotation array column-major; the wrapper
    // converts it to r[row][column] fields here so C# does not need to care.
    typedef struct RP_DepthToRGBExtrinsics {
        float r00, r01, r02;
        float r10, r11, r12;
        float r20, r21, r22;
        float tx, ty, tz;
    } RP_DepthToRGBExtrinsics;

    // Lifecycle
    // Returns 0 on success, <0 on error.
    RP_EXPORT int  RP_Init();
    RP_EXPORT void RP_Shutdown();

    // Writes a simple JSON array of cameras into outJson; returns bytes written (or <0).
    RP_EXPORT int  RP_ListCameras(char* outJson, int outJsonBytes);

    // Open by serial (exact match). If serial == nullptr or "", opens first camera found.
    RP_EXPORT RP_Handle RP_Open(const char* serial);
    RP_EXPORT void RP_Close(RP_Handle h);

    // Stream discovery. Returns 0 on success, <0 if unavailable/error.
    RP_EXPORT int RP_GetDepthStreamInfo(RP_Handle h, RP_StreamInfo* outInfo);
    RP_EXPORT int RP_GetRGBStreamInfo(RP_Handle h, RP_StreamInfo* outInfo);

    // Returns 1 if a raw RGB8/RGBA stream is available, 0 if not, <0 on bad handle.
    RP_EXPORT int RP_HasRGB(RP_Handle h);

    // Depth streaming
    RP_EXPORT int  RP_StartDepth(RP_Handle h);
    RP_EXPORT void RP_StopDepth(RP_Handle h);

    // Copies latest depth uint16 pixels. Returns number of uint16 values written,
    // 0 if no frame is available, <0 on error.
    RP_EXPORT int RP_GetLatestDepthU16(
        RP_Handle h,
        RP_FrameDesc* outDesc,
        uint16_t* outPixels,
        int outPixelsCount
    );

    // RGB streaming. The wrapper always outputs packed RGB24 bytes regardless of
    // whether the selected vendor stream is RGB8 or RGBA.
    RP_EXPORT int  RP_StartRGB(RP_Handle h);
    RP_EXPORT void RP_StopRGB(RP_Handle h);

    // Copies latest RGB frame as RGB24. Returns number of bytes written,
    // 0 if no frame is available, <0 on error.
    RP_EXPORT int RP_GetLatestRGB8(
        RP_Handle h,
        RP_FrameDesc* outDesc,
        uint8_t* outPixels,
        int outBytes
    );

    // Calibration
    RP_EXPORT int RP_GetDepthCalibration(RP_Handle h, RP_DepthCalibration* outCalib);
    RP_EXPORT int RP_GetRGBCalibration(RP_Handle h, RP_RGBCalibration* outCalib);

    // Depth camera -> RGB camera rigid transform.
    RP_EXPORT int RP_GetDepthToRGBExtrinsics(
        RP_Handle h,
        RP_DepthToRGBExtrinsics* outExtrinsics
    );

#ifdef __cplusplus
}
#endif
