# Revopoint Unity wrapper - RGB extension

This package extends the original depth-only `RevopointDepthPlugin` wrapper while keeping the original depth API intact.

## Added native API

- `RP_HasRGB`
- `RP_GetRGBStreamInfo`
- `RP_StartRGB`
- `RP_StopRGB`
- `RP_GetLatestRGB8`
- `RP_GetRGBCalibration`
- `RP_GetDepthToRGBExtrinsics`
- `RP_GetDepthStreamInfo`

`RP_GetLatestRGB8` always returns packed RGB24 bytes to Unity. The native bridge accepts SDK `RGB8` directly and converts SDK `RGBA` to RGB24.

The wrapper intentionally does not treat MJPG/H264 compressed bytes as raw RGB. If a device exposes only compressed RGB profiles, `RP_HasRGB` will return false and depth will continue normally.

## Original depth bug fixed

The old Unity script guessed a first depth buffer of 640x480. The old native function returned `buffer too small` before reporting the actual frame dimensions, so a larger mode could never recover. The patched wrapper exposes stream info before allocation and also fills frame metadata before a buffer-size error.

## Build on Windows

Requirements:

- Visual Studio 2022 with **Desktop development with C++**
- CMake on PATH
- x64 build

Run:

`BUILD_RGB_WRAPPER.bat`

The output folder will be:

`DLL_for_Unity_RGB\`

containing:

- `RevopointDepthPlugin.dll` - newly built wrapper
- `3DCamera.dll` - vendor SDK runtime

Copy **both** into your Unity project's:

`Assets\Plugins\x86_64\`

Do not leave the old `RevopointDepthPlugin.dll` elsewhere under `Assets`, otherwise Unity may load the wrong copy and make the whole exercise needlessly theatrical.

## Unity

Replace your old `RevopointDepthDevice.cs` with the version in `Unity\`.

The component now exposes:

- `depthTexture` (`R16`)
- `rgbTexture` (`RGB24`)
- `rgbAvailable`
- depth and RGB stream dimensions/FPS/format
- depth calibration
- RGB calibration
- depth-to-RGB extrinsics
- depth and RGB timestamps

Enable **Enable RGB** in the Inspector.

If the physical camera reports no compatible RGB stream, Unity logs a warning and depth continues.

## Quick RGB display test

The optional `RevopointRGBPreview.cs` can display the live RGB texture on a UI `RawImage`:

1. Add a Canvas and RawImage.
2. Add `RevopointRGBPreview` to any GameObject.
3. Assign the `RevopointDepthDevice` and RawImage references.
4. Enter Play mode.

## Important hardware caveat

The vendor SDK defines both `CAMERA_MINI_NO_RGB` and `CAMERA_MINI_NORMAL`. The software therefore cannot manufacture RGB on a hardware variant that does not expose an RGB sensor/stream. `rgbAvailable` is the runtime check that matters.

## Registration

The wrapper exposes the SDK's depth-to-RGB rigid transform plus separate camera intrinsics. That is enough information to project a depth-camera 3D point into RGB image coordinates later. The translation values are passed through exactly as supplied by the vendor SDK; do not silently assume Unity metres without verifying the SDK/device units in your geometry path.
