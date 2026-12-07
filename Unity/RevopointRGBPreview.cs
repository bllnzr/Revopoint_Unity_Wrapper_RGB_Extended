using UnityEngine;
using UnityEngine.UI;

public class RevopointRGBPreview : MonoBehaviour
{
    public RevopointDepthDevice device;
    public RawImage target;

    private void Update()
    {
        if (device == null || target == null)
            return;

        if (device.rgbTexture != null && target.texture != device.rgbTexture)
            target.texture = device.rgbTexture;
    }
}
