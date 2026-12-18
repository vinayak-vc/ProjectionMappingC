using System;
using System.Runtime.InteropServices;
using NUnit.Framework;

namespace ViitorX.PMTrack.Tests
{
    public class PMTrackMarshallingTests
    {
        [Test]
        public void StructSizes_MatchFrozenCAbi()
        {
            Assert.AreEqual(88, Marshal.SizeOf<PmtObject>(), "pmt_object_t size");
            Assert.AreEqual(88, Marshal.SizeOf<PmtObjectBlit>(), "pmt_object_t blittable size");
            Assert.AreEqual(40, Marshal.SizeOf<PmtStats>(), "pmt_stats_t size");
            Assert.AreEqual(64, Marshal.SizeOf<PmtStatsEx>(), "pmt_stats_ex_t size");
            Assert.AreEqual(848, Marshal.SizeOf<PmtConfig>(), "pmt_config_t size");
        }

        [Test]
        public void PmtObject_FieldOffsets_MatchFrozenCAbi()
        {
            Assert.AreEqual(0, (int)Marshal.OffsetOf<PmtObject>(nameof(PmtObject.trackId)));
            Assert.AreEqual(4, (int)Marshal.OffsetOf<PmtObject>(nameof(PmtObject.typeId)));
            Assert.AreEqual(36, (int)Marshal.OffsetOf<PmtObject>(nameof(PmtObject.instanceId)));
            Assert.AreEqual(40, (int)Marshal.OffsetOf<PmtObject>(nameof(PmtObject.team)));
            Assert.AreEqual(44, (int)Marshal.OffsetOf<PmtObject>(nameof(PmtObject.cls)));
            Assert.AreEqual(48, (int)Marshal.OffsetOf<PmtObject>(nameof(PmtObject.state)));
            Assert.AreEqual(52, (int)Marshal.OffsetOf<PmtObject>(nameof(PmtObject.xMm)));
            Assert.AreEqual(56, (int)Marshal.OffsetOf<PmtObject>(nameof(PmtObject.yMm)));
            Assert.AreEqual(60, (int)Marshal.OffsetOf<PmtObject>(nameof(PmtObject.thetaDeg)));
            Assert.AreEqual(64, (int)Marshal.OffsetOf<PmtObject>(nameof(PmtObject.vxMmS)));
            Assert.AreEqual(68, (int)Marshal.OffsetOf<PmtObject>(nameof(PmtObject.vyMmS)));
            Assert.AreEqual(72, (int)Marshal.OffsetOf<PmtObject>(nameof(PmtObject.confidence)));
            Assert.AreEqual(80, (int)Marshal.OffsetOf<PmtObject>(nameof(PmtObject.deviceTimestampUs)));
        }

        [Test]
        public void PmtStats_FieldOffsets_MatchFrozenCAbi()
        {
            Assert.AreEqual(0, (int)Marshal.OffsetOf<PmtStats>(nameof(PmtStats.seq)));
            Assert.AreEqual(8, (int)Marshal.OffsetOf<PmtStats>(nameof(PmtStats.deviceTimestampUs)));
            Assert.AreEqual(16, (int)Marshal.OffsetOf<PmtStats>(nameof(PmtStats.perceptionMs)));
            Assert.AreEqual(20, (int)Marshal.OffsetOf<PmtStats>(nameof(PmtStats.latencyMs)));
            Assert.AreEqual(24, (int)Marshal.OffsetOf<PmtStats>(nameof(PmtStats.depthFps)));
            Assert.AreEqual(28, (int)Marshal.OffsetOf<PmtStats>(nameof(PmtStats.irFps)));
            Assert.AreEqual(32, (int)Marshal.OffsetOf<PmtStats>(nameof(PmtStats.droppedFrames)));
            Assert.AreEqual(36, (int)Marshal.OffsetOf<PmtStats>(nameof(PmtStats.deviceState)));
        }

        [Test]
        public void PmtStatsEx_FieldOffsets_MatchFrozenCAbi()
        {
            Assert.AreEqual(0, (int)Marshal.OffsetOf<PmtStatsEx>(nameof(PmtStatsEx.baseStats)));
            Assert.AreEqual(40, (int)Marshal.OffsetOf<PmtStatsEx>(nameof(PmtStatsEx.perceptionP50Ms)));
            Assert.AreEqual(44, (int)Marshal.OffsetOf<PmtStatsEx>(nameof(PmtStatsEx.perceptionP95Ms)));
            Assert.AreEqual(48, (int)Marshal.OffsetOf<PmtStatsEx>(nameof(PmtStatsEx.latencyP50Ms)));
            Assert.AreEqual(52, (int)Marshal.OffsetOf<PmtStatsEx>(nameof(PmtStatsEx.latencyP95Ms)));
            Assert.AreEqual(56, (int)Marshal.OffsetOf<PmtStatsEx>(nameof(PmtStatsEx.objectCount)));
            Assert.AreEqual(60, (int)Marshal.OffsetOf<PmtStatsEx>(nameof(PmtStatsEx.flags)));
        }

        [Test]
        public void PmtConfig_FieldOffsets_MatchFrozenCAbi()
        {
            Assert.AreEqual(0, (int)Marshal.OffsetOf<PmtConfig>(nameof(PmtConfig.rigProfilePath)));
            Assert.AreEqual(260, (int)Marshal.OffsetOf<PmtConfig>(nameof(PmtConfig.cataloguePath)));
            Assert.AreEqual(520, (int)Marshal.OffsetOf<PmtConfig>(nameof(PmtConfig.replayPath)));
            Assert.AreEqual(780, (int)Marshal.OffsetOf<PmtConfig>(nameof(PmtConfig.oscOutHost)));
            Assert.AreEqual(844, (int)Marshal.OffsetOf<PmtConfig>(nameof(PmtConfig.oscOutPort)));
        }

        [Test]
        public void Enums_MatchFrozenCAbiValues()
        {
            Assert.AreEqual(0, (int)PmtStatus.Ok);
            Assert.AreEqual(1, (int)PmtStatus.InvalidArgument);
            Assert.AreEqual(2, (int)PmtStatus.InvalidHandle);
            Assert.AreEqual(3, (int)PmtStatus.Device);
            Assert.AreEqual(4, (int)PmtStatus.Calibration);
            Assert.AreEqual(5, (int)PmtStatus.Io);
            Assert.AreEqual(6, (int)PmtStatus.Unknown);

            Assert.AreEqual(0, (int)PmtClass.Card);
            Assert.AreEqual(1, (int)PmtClass.Book);
            Assert.AreEqual(2, (int)PmtClass.Mold);

            Assert.AreEqual(0, (int)PmtState.Appearing);
            Assert.AreEqual(1, (int)PmtState.Moving);
            Assert.AreEqual(2, (int)PmtState.Settling);
            Assert.AreEqual(3, (int)PmtState.Placed);
            Assert.AreEqual(4, (int)PmtState.Occluded);
            Assert.AreEqual(5, (int)PmtState.Lifted);
            Assert.AreEqual(6, (int)PmtState.Removed);

            Assert.AreEqual(0, (int)PmtImage.Depth);
            Assert.AreEqual(1, (int)PmtImage.Ir);
            Assert.AreEqual(2, (int)PmtImage.Colour);
            Assert.AreEqual(3, (int)PmtImage.Height);
        }

        [Test]
        public void Utf8FixedStringHelpers_RoundTripAndTruncateSafely()
        {
            var cfg = PmtConfig.CreateEmpty();
            cfg.SetRigProfilePath("config/rigs/sim/rig_calibration.json");
            cfg.SetCataloguePath("content/objects");
            cfg.SetReplayPath("synthetic:");
            cfg.SetOscOutHost("127.0.0.1");
            cfg.oscOutPort = 9100;

            Assert.AreEqual("config/rigs/sim/rig_calibration.json", cfg.GetRigProfilePath());
            Assert.AreEqual("content/objects", cfg.GetCataloguePath());
            Assert.AreEqual("synthetic:", cfg.GetReplayPath());
            Assert.AreEqual("127.0.0.1", cfg.GetOscOutHost());

            // Multi-byte UTF-8 truncation must always NUL-terminate and never leave a broken trailing sequence.
            string longUtf8 = new string('\u00E9', 20); // 40 UTF-8 bytes
            byte[] encoded = PMTrackNative.EncodeUtf8Z(longUtf8, 32);
            Assert.AreEqual(32, encoded.Length);
            Assert.AreEqual(0, encoded[31]);
            string decoded = PMTrackNative.DecodeUtf8Z(encoded);
            Assert.AreEqual(new string('\u00E9', 15), decoded);
        }
    }
}
