using System;
using System.Runtime.InteropServices;
using System.Text;

namespace ViitorX.PMTrack
{
    /// <summary>Status codes returned by the PMTrack C API. Mirrors <c>pmt_status_t</c>.</summary>
    public enum PmtStatus : int
    {
        Ok = 0,
        InvalidArgument = 1,
        InvalidHandle = 2,
        Device = 3,
        Calibration = 4,
        Io = 5,
        Unknown = 6
    }

    /// <summary>Class of a tracked tabletop object. Mirrors <c>pmt_class_t</c>.</summary>
    public enum PmtClass : int
    {
        Card = 0,
        Book = 1,
        Mold = 2
    }

    /// <summary>Lifecycle state of a tracked object. Mirrors <c>pmt_state_t</c>.</summary>
    public enum PmtState : int
    {
        Appearing = 0,
        Moving = 1,
        Settling = 2,
        Placed = 3,
        Occluded = 4,
        Lifted = 5,
        Removed = 6
    }

    /// <summary>Selector for <see cref="PMTrackNative.pmt_tracker_copy_debug_image"/>. Mirrors <c>pmt_image_t</c>.</summary>
    public enum PmtImage : int
    {
        Depth = 0,
        Ir = 1,
        Colour = 2,
        Height = 3
    }

    /// <summary>Log callback matching <c>pmt_log_callback_t</c>.</summary>
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    public delegate void PmtLogCallback(int level, IntPtr message, IntPtr userData);

    /// <summary>
    /// One tracked object in table coordinates (mm, table frame). Mirrors <c>pmt_object_t</c> (size 88, align 8).
    /// </summary>
    [StructLayout(LayoutKind.Sequential, Pack = 8)]
    public struct PmtObject
    {
        public int trackId;
        [MarshalAs(UnmanagedType.ByValArray, SizeConst = PMTrackNative.MaxTypeId)]
        public byte[] typeId;
        public int instanceId;
        public int team;
        public PmtClass cls;
        public PmtState state;
        public float xMm;
        public float yMm;
        public float thetaDeg;
        public float vxMmS;
        public float vyMmS;
        public float confidence;
        public long deviceTimestampUs;

        /// <summary>Decodes the NUL-terminated UTF-8 <see cref="typeId"/> buffer.</summary>
        public string GetTypeId() => PMTrackNative.DecodeUtf8Z(typeId);
    }

    /// <summary>
    /// Blittable mirror of <c>pmt_object_t</c> (size 88, align 8) with inline 32-byte <c>typeId</c>
    /// stored as 8 <c>int</c>s so <see cref="PMTrackNative.pmt_tracker_get_objects"/> pins the array
    /// with zero managed allocations per poll.
    /// </summary>
    [StructLayout(LayoutKind.Sequential, Pack = 8)]
    public struct PmtObjectBlit
    {
        public int trackId;
        public int typeId0, typeId1, typeId2, typeId3, typeId4, typeId5, typeId6, typeId7;
        public int instanceId;
        public int team;
        public PmtClass cls;
        public PmtState state;
        public float xMm;
        public float yMm;
        public float thetaDeg;
        public float vxMmS;
        public float vyMmS;
        public float confidence;
        public long deviceTimestampUs;

        /// <summary>Decodes the inline UTF-8 <c>typeId</c> using a caller-owned 32-byte scratch buffer.</summary>
        public string DecodeTypeId(byte[] scratch32)
        {
            WriteInt32Le(scratch32, 0, typeId0);
            WriteInt32Le(scratch32, 4, typeId1);
            WriteInt32Le(scratch32, 8, typeId2);
            WriteInt32Le(scratch32, 12, typeId3);
            WriteInt32Le(scratch32, 16, typeId4);
            WriteInt32Le(scratch32, 20, typeId5);
            WriteInt32Le(scratch32, 24, typeId6);
            WriteInt32Le(scratch32, 28, typeId7);
            return PMTrackNative.DecodeUtf8Z(scratch32);
        }

        private static void WriteInt32Le(byte[] dst, int offset, int v)
        {
            dst[offset] = (byte)v;
            dst[offset + 1] = (byte)(v >> 8);
            dst[offset + 2] = (byte)(v >> 16);
            dst[offset + 3] = (byte)(v >> 24);
        }
    }

    /// <summary>
    /// Tracker statistics. Mirrors <c>pmt_stats_t</c> (size 40, align 8).
    /// </summary>
    [StructLayout(LayoutKind.Sequential, Pack = 8)]
    public struct PmtStats
    {
        public long seq;
        public long deviceTimestampUs;
        public float perceptionMs;
        public float latencyMs;
        public float depthFps;
        public float irFps;
        public int droppedFrames;
        public int deviceState;
    }

    /// <summary>
    /// Extended statistics with percentiles and health flags. Mirrors <c>pmt_stats_ex_t</c> (size 64, align 8).
    /// </summary>
    [StructLayout(LayoutKind.Sequential, Pack = 8)]
    public struct PmtStatsEx
    {
        public PmtStats baseStats;
        public float perceptionP50Ms;
        public float perceptionP95Ms;
        public float latencyP50Ms;
        public float latencyP95Ms;
        public int objectCount;
        public int flags;
    }

    /// <summary>
    /// Tracker configuration. Mirrors <c>pmt_config_t</c> (size 848, align 4).
    /// </summary>
    [StructLayout(LayoutKind.Sequential, Pack = 4)]
    public struct PmtConfig
    {
        [MarshalAs(UnmanagedType.ByValArray, SizeConst = PMTrackNative.MaxPath)]
        public byte[] rigProfilePath;
        [MarshalAs(UnmanagedType.ByValArray, SizeConst = PMTrackNative.MaxPath)]
        public byte[] cataloguePath;
        [MarshalAs(UnmanagedType.ByValArray, SizeConst = PMTrackNative.MaxPath)]
        public byte[] replayPath;
        [MarshalAs(UnmanagedType.ByValArray, SizeConst = PMTrackNative.MaxHost)]
        public byte[] oscOutHost;
        public int oscOutPort;

        /// <summary>Creates a zero-initialized config with properly sized byte arrays.</summary>
        public static PmtConfig CreateEmpty() => new PmtConfig
        {
            rigProfilePath = new byte[PMTrackNative.MaxPath],
            cataloguePath = new byte[PMTrackNative.MaxPath],
            replayPath = new byte[PMTrackNative.MaxPath],
            oscOutHost = new byte[PMTrackNative.MaxHost],
            oscOutPort = 0
        };

        public void SetRigProfilePath(string value) =>
            rigProfilePath = PMTrackNative.EncodeUtf8Z(value, PMTrackNative.MaxPath);

        public void SetCataloguePath(string value) =>
            cataloguePath = PMTrackNative.EncodeUtf8Z(value, PMTrackNative.MaxPath);

        public void SetReplayPath(string value) =>
            replayPath = PMTrackNative.EncodeUtf8Z(value, PMTrackNative.MaxPath);

        public void SetOscOutHost(string value) =>
            oscOutHost = PMTrackNative.EncodeUtf8Z(value, PMTrackNative.MaxHost);

        public string GetRigProfilePath() => PMTrackNative.DecodeUtf8Z(rigProfilePath);
        public string GetCataloguePath() => PMTrackNative.DecodeUtf8Z(cataloguePath);
        public string GetReplayPath() => PMTrackNative.DecodeUtf8Z(replayPath);
        public string GetOscOutHost() => PMTrackNative.DecodeUtf8Z(oscOutHost);
    }

    /// <summary>
    /// Raw P/Invoke bindings to <c>PMTrackSDK.dll</c> matching the frozen v1 C API
    /// (<c>include/PMTrack/C_API/Types.h</c> and <c>TrackerAPI.h</c>).
    /// </summary>
    public static class PMTrackNative
    {
        public const string LibraryName = "PMTrackSDK";

        public const int MaxPath = 260;
        public const int MaxHost = 64;
        public const int MaxTypeId = 32;

        public const int StatsFlagCalibDrift = 1;
        public const float CalibDriftThresholdMm = 2.0f;

        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern void pmt_get_version(out int major, out int minor, out int patch);

        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern IntPtr pmt_get_last_error();

        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern void pmt_config_default(out PmtConfig cfg);

        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern IntPtr pmt_tracker_create(ref PmtConfig cfg);

        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern void pmt_tracker_destroy(IntPtr tracker);

        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern PmtStatus pmt_tracker_start(IntPtr tracker);

        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern PmtStatus pmt_tracker_stop(IntPtr tracker);

        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern long pmt_tracker_latest_seq(IntPtr tracker);

        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern PmtStatus pmt_tracker_get_objects(
            IntPtr tracker,
            [Out] PmtObject[] outObjects,
            int capacity,
            out int outCount,
            out long outSeq);

        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern PmtStatus pmt_tracker_get_objects(
            IntPtr tracker,
            [In, Out] PmtObjectBlit[] outObjects,
            int capacity,
            out int outCount,
            out long outSeq);

        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern PmtStatus pmt_tracker_get_stats(IntPtr tracker, out PmtStats outStats);

        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern PmtStatus pmt_tracker_get_stats_ex(IntPtr tracker, out PmtStatsEx outStats);

        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern PmtStatus pmt_tracker_copy_debug_image(
            IntPtr tracker,
            int which,
            [Out] byte[] buf,
            UIntPtr cap,
            out int w,
            out int h);

        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern PmtStatus pmt_record_start(
            IntPtr tracker,
            [MarshalAs(UnmanagedType.LPUTF8Str)] string dir);

        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern PmtStatus pmt_record_stop(IntPtr tracker);

        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern PmtStatus pmt_tracker_reload_rig(IntPtr tracker);

        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern PmtStatus pmt_calib_health_check(IntPtr tracker, out float outDriftMm);

        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern PmtStatus pmt_log_configure(
            [MarshalAs(UnmanagedType.LPUTF8Str)] string dir,
            int level,
            int keepDays);

        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern void pmt_log_set_callback(PmtLogCallback cb, IntPtr userData);

        /// <summary>Managed wrapper around <see cref="pmt_get_last_error"/>.</summary>
        public static string GetLastError() => DecodeUtf8Z(pmt_get_last_error());

        /// <summary>Decodes a NUL-terminated UTF-8 unmanaged string pointer.</summary>
        public static string DecodeUtf8Z(IntPtr ptr)
        {
            if (ptr == IntPtr.Zero) return string.Empty;
            int len = 0;
            while (Marshal.ReadByte(ptr, len) != 0) len++;
            if (len == 0) return string.Empty;
            var buf = new byte[len];
            Marshal.Copy(ptr, buf, 0, len);
            return Encoding.UTF8.GetString(buf);
        }

        /// <summary>Decodes a NUL-terminated UTF-8 fixed byte array.</summary>
        public static string DecodeUtf8Z(byte[] buf)
        {
            if (buf == null || buf.Length == 0) return string.Empty;
            int len = Array.IndexOf(buf, (byte)0);
            if (len < 0) len = buf.Length;
            return len == 0 ? string.Empty : Encoding.UTF8.GetString(buf, 0, len);
        }

        /// <summary>Encodes a string as NUL-terminated UTF-8 in a fixed-size byte array.</summary>
        public static byte[] EncodeUtf8Z(string value, int capacity)
        {
            if (capacity <= 0) throw new ArgumentOutOfRangeException(nameof(capacity));
            var buf = new byte[capacity];
            if (string.IsNullOrEmpty(value)) return buf;

            byte[] utf8 = Encoding.UTF8.GetBytes(value);
            int copyLen = Math.Min(utf8.Length, capacity - 1);
            // Avoid splitting a multi-byte UTF-8 sequence when truncating.
            if (copyLen < utf8.Length)
            {
                while (copyLen > 0 && (utf8[copyLen] & 0xC0) == 0x80)
                    copyLen--;
            }
            Buffer.BlockCopy(utf8, 0, buf, 0, copyLen);
            return buf;
        }
    }
}
