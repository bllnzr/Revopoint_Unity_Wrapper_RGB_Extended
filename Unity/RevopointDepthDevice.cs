using System;
using System.Runtime.InteropServices;
using Unity.Collections;
using Unity.Collections.LowLevel.Unsafe;
using UnityEngine;

public class RevopointDepthDevice : MonoBehaviour
{
    [StructLayout(LayoutKind.Sequential)]
    private struct RP_FrameDesc
    {
        public int width;
        public int height;
        public int strideBytes;
        public int streamFormat;
        public float depthScale;
        public double timestampMs;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct RP_StreamInfo
    {
        public int width;
        public int height;
        public float fps;
        public int streamFormat;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct RP_DepthCalibration
    {
        public int width;
        public int height;
        public float fx, fy;
        public float cx, cy;
        public float k1, k2, k3, k4, k5;
        public float depthScale;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct RP_RGBCalibration
    {
        public int width;
        public int height;
        public float fx, fy;
        public float cx, cy;
        public float k1, k2, k3, k4, k5;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct RP_DepthToRGBExtrinsics
    {
        public float r00, r01, r02;
        public float r10, r11, r12;
        public float r20, r21, r22;
        public float tx, ty, tz;

        public Matrix4x4 ToMatrix4x4()
        {
            Matrix4x4 m = Matrix4x4.identity;

            m.m00 = r00; m.m01 = r01; m.m02 = r02; m.m03 = tx;
            m.m10 = r10; m.m11 = r11; m.m12 = r12; m.m13 = ty;
            m.m20 = r20; m.m21 = r21; m.m22 = r22; m.m23 = tz;

            return m;
        }
    }

#if UNITY_STANDALONE_WIN || UNITY_EDITOR_WIN
    private const string DLL = "RevopointDepthPlugin";
#else
    private const string DLL = "RevopointDepthPlugin";
#endif

    [DllImport(DLL)] private static extern int RP_Init();
    [DllImport(DLL)] private static extern void RP_Shutdown();
    [DllImport(DLL)] private static extern IntPtr RP_Open(string serial);
    [DllImport(DLL)] private static extern void RP_Close(IntPtr h);

    [DllImport(DLL)]
    private static extern int RP_GetDepthStreamInfo(IntPtr h, ref RP_StreamInfo info);

    [DllImport(DLL)]
    private static extern int RP_GetRGBStreamInfo(IntPtr h, ref RP_StreamInfo info);

    [DllImport(DLL)] private static extern int RP_HasRGB(IntPtr h);

    [DllImport(DLL)] private static extern int RP_StartDepth(IntPtr h);
    [DllImport(DLL)] private static extern void RP_StopDepth(IntPtr h);

    [DllImport(DLL)]
    private static extern int RP_GetLatestDepthU16(
        IntPtr h,
        ref RP_FrameDesc desc,
        IntPtr outPixels,
        int outPixelsCount
    );

    [DllImport(DLL)] private static extern int RP_StartRGB(IntPtr h);
    [DllImport(DLL)] private static extern void RP_StopRGB(IntPtr h);

    [DllImport(DLL)]
    private static extern int RP_GetLatestRGB8(
        IntPtr h,
        ref RP_FrameDesc desc,
        IntPtr outPixels,
        int outBytes
    );

    [DllImport(DLL)]
    private static extern int RP_GetDepthCalibration(
        IntPtr h,
        ref RP_DepthCalibration calibration
    );

    [DllImport(DLL)]
    private static extern int RP_GetRGBCalibration(
        IntPtr h,
        ref RP_RGBCalibration calibration
    );

    [DllImport(DLL)]
    private static extern int RP_GetDepthToRGBExtrinsics(
        IntPtr h,
        ref RP_DepthToRGBExtrinsics extrinsics
    );

    [Header("Device")]
    [Tooltip("Leave empty to open the first Revopoint camera found.")]
    public string serial = "";

    [Header("Streams")]
    public bool enableRGB = true;

    [Header("Live textures")]
    public Texture2D depthTexture;
    public Texture2D rgbTexture;

    [Header("Runtime status")]
    public bool rgbAvailable;
    public float depthScale = 1.0f;
    public double depthTimestampMs;
    public double rgbTimestampMs;
    public RP_StreamInfo depthStreamInfo;
    public RP_StreamInfo rgbStreamInfo;

    [Header("Calibration")]
    public RP_DepthCalibration depthCalibration;
    public RP_RGBCalibration rgbCalibration;
    public RP_DepthToRGBExtrinsics depthToRGBExtrinsics;

    private IntPtr _handle = IntPtr.Zero;
    private RP_FrameDesc _depthDesc;
    private RP_FrameDesc _rgbDesc;

    private NativeArray<ushort> _depth;
    private NativeArray<byte> _rgb;

    private int _depthWidth;
    private int _depthHeight;
    private int _rgbWidth;
    private int _rgbHeight;

    private bool _depthStarted;
    private bool _rgbStarted;

    private void Start()
    {
        int init = RP_Init();
        if (init != 0)
            throw new Exception($"RP_Init failed ({init})");

        _handle = RP_Open(string.IsNullOrEmpty(serial) ? null : serial);
        if (_handle == IntPtr.Zero)
            throw new Exception("RP_Open failed");

        // Query dimensions before allocating buffers. No more 640x480 guessing.
        int depthInfoResult = RP_GetDepthStreamInfo(_handle, ref depthStreamInfo);
        if (depthInfoResult != 0)
        {
            ShutdownDevice();
            throw new Exception($"RP_GetDepthStreamInfo failed ({depthInfoResult})");
        }

        AllocateDepth(depthStreamInfo.width, depthStreamInfo.height);

        int depthStart = RP_StartDepth(_handle);
        if (depthStart != 0)
        {
            ShutdownDevice();
            throw new Exception($"RP_StartDepth failed ({depthStart})");
        }
        _depthStarted = true;

        // Calibration is best-effort. Failure should not kill streaming.
        int depthCalResult = RP_GetDepthCalibration(_handle, ref depthCalibration);
        if (depthCalResult != 0)
            Debug.LogWarning($"Revopoint: depth calibration unavailable ({depthCalResult}).");

        int hasRgbResult = RP_HasRGB(_handle);
        rgbAvailable = hasRgbResult == 1;

        if (enableRGB && rgbAvailable)
        {
            int rgbInfoResult = RP_GetRGBStreamInfo(_handle, ref rgbStreamInfo);
            if (rgbInfoResult == 0)
            {
                AllocateRGB(rgbStreamInfo.width, rgbStreamInfo.height);

                int rgbStart = RP_StartRGB(_handle);
                if (rgbStart == 0)
                {
                    _rgbStarted = true;

                    int rgbCalResult = RP_GetRGBCalibration(_handle, ref rgbCalibration);
                    if (rgbCalResult != 0)
                        Debug.LogWarning($"Revopoint: RGB calibration unavailable ({rgbCalResult}).");

                    int extrinsicsResult = RP_GetDepthToRGBExtrinsics(_handle, ref depthToRGBExtrinsics);
                    if (extrinsicsResult != 0)
                        Debug.LogWarning($"Revopoint: depth-to-RGB extrinsics unavailable ({extrinsicsResult}).");
                }
                else
                {
                    rgbAvailable = false;
                    Debug.LogWarning($"Revopoint: RGB stream exists but RP_StartRGB failed ({rgbStart}). Depth will continue.");
                }
            }
            else
            {
                rgbAvailable = false;
                Debug.LogWarning($"Revopoint: RGB stream info unavailable ({rgbInfoResult}). Depth will continue.");
            }
        }
        else if (enableRGB && !rgbAvailable)
        {
            Debug.LogWarning("Revopoint: this camera/SDK configuration reports no raw RGB8/RGBA stream. Depth will continue.");
        }

        Debug.Log(
            $"Revopoint depth: {depthStreamInfo.width}x{depthStreamInfo.height} " +
            $"@ {depthStreamInfo.fps:F1} fps, format=0x{depthStreamInfo.streamFormat:X}. " +
            $"RGB available: {rgbAvailable}." +
            (_rgbStarted
                ? $" RGB: {rgbStreamInfo.width}x{rgbStreamInfo.height} @ {rgbStreamInfo.fps:F1} fps, format=0x{rgbStreamInfo.streamFormat:X}."
                : "")
        );
    }

    private void Update()
    {
        if (_handle == IntPtr.Zero)
            return;

        UpdateDepth();

        if (_rgbStarted)
            UpdateRGB();
    }

    private unsafe void UpdateDepth()
    {
        if (!_depth.IsCreated || _depth.Length == 0)
            return;

        IntPtr ptr = (IntPtr)NativeArrayUnsafeUtility.GetUnsafePtr(_depth);
        int written = RP_GetLatestDepthU16(
            _handle,
            ref _depthDesc,
            ptr,
            _depth.Length
        );

        if (written == 0)
            return;

        if (written < 0)
        {
            // Native side reports dimensions before returning buffer-too-small.
            if (_depthDesc.width > 0 && _depthDesc.height > 0 &&
                (_depthDesc.width != _depthWidth || _depthDesc.height != _depthHeight))
            {
                AllocateDepth(_depthDesc.width, _depthDesc.height);
            }
            return;
        }

        if (_depthDesc.width != _depthWidth || _depthDesc.height != _depthHeight)
        {
            AllocateDepth(_depthDesc.width, _depthDesc.height);
            return;
        }

        depthScale = _depthDesc.depthScale;
        depthTimestampMs = _depthDesc.timestampMs;

        if (depthTexture == null ||
            depthTexture.width != _depthWidth ||
            depthTexture.height != _depthHeight)
        {
            depthTexture = new Texture2D(
                _depthWidth,
                _depthHeight,
                TextureFormat.R16,
                false,
                true
            );
            depthTexture.wrapMode = TextureWrapMode.Clamp;
            depthTexture.filterMode = FilterMode.Point;
        }

        depthTexture.LoadRawTextureData(_depth);
        depthTexture.Apply(false, false);
    }

    private unsafe void UpdateRGB()
    {
        if (!_rgb.IsCreated || _rgb.Length == 0)
            return;

        IntPtr ptr = (IntPtr)NativeArrayUnsafeUtility.GetUnsafePtr(_rgb);
        int written = RP_GetLatestRGB8(
            _handle,
            ref _rgbDesc,
            ptr,
            _rgb.Length
        );

        if (written == 0)
            return;

        if (written < 0)
        {
            if (_rgbDesc.width > 0 && _rgbDesc.height > 0 &&
                (_rgbDesc.width != _rgbWidth || _rgbDesc.height != _rgbHeight))
            {
                AllocateRGB(_rgbDesc.width, _rgbDesc.height);
            }
            return;
        }

        if (_rgbDesc.width != _rgbWidth || _rgbDesc.height != _rgbHeight)
        {
            AllocateRGB(_rgbDesc.width, _rgbDesc.height);
            return;
        }

        rgbTimestampMs = _rgbDesc.timestampMs;

        if (rgbTexture == null ||
            rgbTexture.width != _rgbWidth ||
            rgbTexture.height != _rgbHeight)
        {
            rgbTexture = new Texture2D(
                _rgbWidth,
                _rgbHeight,
                TextureFormat.RGB24,
                false,
                false
            );
            rgbTexture.wrapMode = TextureWrapMode.Clamp;
            rgbTexture.filterMode = FilterMode.Bilinear;
        }

        rgbTexture.LoadRawTextureData(_rgb);
        rgbTexture.Apply(false, false);
    }

    private void AllocateDepth(int width, int height)
    {
        if (width <= 0 || height <= 0)
            return;

        if (_depth.IsCreated)
            _depth.Dispose();

        _depthWidth = width;
        _depthHeight = height;
        _depth = new NativeArray<ushort>(width * height, Allocator.Persistent, NativeArrayOptions.UninitializedMemory);
    }

    private void AllocateRGB(int width, int height)
    {
        if (width <= 0 || height <= 0)
            return;

        if (_rgb.IsCreated)
            _rgb.Dispose();

        _rgbWidth = width;
        _rgbHeight = height;
        _rgb = new NativeArray<byte>(width * height * 3, Allocator.Persistent, NativeArrayOptions.UninitializedMemory);
    }

    public Matrix4x4 GetDepthToRGBMatrix()
    {
        return depthToRGBExtrinsics.ToMatrix4x4();
    }

    private void OnDestroy()
    {
        ShutdownDevice();
    }

    private void ShutdownDevice()
    {
        if (_handle != IntPtr.Zero)
        {
            if (_rgbStarted)
            {
                RP_StopRGB(_handle);
                _rgbStarted = false;
            }

            if (_depthStarted)
            {
                RP_StopDepth(_handle);
                _depthStarted = false;
            }

            RP_Close(_handle);
            _handle = IntPtr.Zero;
        }

        if (_rgb.IsCreated)
            _rgb.Dispose();

        if (_depth.IsCreated)
            _depth.Dispose();

        RP_Shutdown();
    }
}
