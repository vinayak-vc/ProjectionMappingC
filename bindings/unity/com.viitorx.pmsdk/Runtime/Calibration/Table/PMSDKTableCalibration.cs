using System;
using System.Collections.Generic;
using UnityEngine;

namespace vxpmsdk.Components
{
    /// <summary>Glue between the native undistortion and the double-precision table calibration.</summary>
    public static class PMSDKTableCalibration
    {
        /// <summary>
        /// Removes lens distortion (native, same model as the existing calibration) from raw camera pixels. The result is in
        /// the same pixel coordinates, to be used with the camera's K (<see cref="PMSDKPinhole.FromCamera"/>).
        /// Needs the native ProjectionMappingSDK library.
        /// </summary>
        public static bool TryUndistort(IList<PMSDKVec2d> raw, PMSDKCameraIntrinsics intrinsics, out PMSDKVec2d[] undistorted, out string error)
        {
            Vector2[] input = new Vector2[raw.Count];
            for (int i = 0; i < input.Length; i++) {
                input[i] = new Vector2((float)raw[i].X, (float)raw[i].Y);
            }
            Vector2[] output;
            undistorted = null;
            if (!PMSDKAutoAdjustNative.TryUndistort(input, intrinsics, out output, out error)) {
                return false;
            }
            undistorted = new PMSDKVec2d[output.Length];
            for (int i = 0; i < output.Length; i++) {
                undistorted[i] = new PMSDKVec2d(output[i].x, output[i].y);
            }
            return true;
        }
    }
}
