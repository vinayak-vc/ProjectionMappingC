"""Regenerates pmtrack/tests/data/sessions/py_mini with the Python reference writer.

Crops six frames (rows 100..105) of a real recording to 320x200 and rewrites them with
tools/m0_session.py of the PMArtGen repo (zlib level 1 for depth/mono, raw for colour), plus
expected.json (per-stream seq + device timestamp lists, CRC of every payload) so the C++ tests can
check bit-exact reads. Usage:
    python make_py_mini.py <PMArtGen repo> <source session, e.g. recordings/acc60> <out dir>
"""
import json, sys, zlib
from pathlib import Path

repo, src, out = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3])
sys.path.insert(0, str(repo / "tools"))
import numpy as np
from m0_session import FrameRecord, Session, SessionWriter, StreamSpec, encode_payload

s = Session(src)
W, H, X0, Y0, N, FIRST = 320, 200, 400, 300, 6, 100
specs = [StreamSpec("colour", "CAM_A", W, H, "NV12", "raw"),
         StreamSpec("mono", "CAM_B", W, H, "GRAY8", "zlib"),
         StreamSpec("depth", "CAM_B", W, H, "DEPTH_U16_MM", "zlib")]
header = {"schema": "pmartgen.session/1", "session_name": "py_mini", "created_utc": s.index["created_utc"],
          "tool": {"name": "make_py_mini.py", "version": "1"}, "calibration": s.index["calibration"],
          "settings": s.index.get("settings", {}), "compression": {"encoding": "mixed", "zlib_level": 1},
          "units": s.index.get("units", {})}
w = SessionWriter(out, header, specs)
expected = {}
for sp in specs:
    expected[sp.name] = []
    frames = list(s.frames(sp.name))[FIRST:FIRST + N]
    for fr in frames:
        a = fr.array()
        if sp.pixel_format == "NV12":
            y = a[:800, :][Y0:Y0 + H, X0:X0 + W]
            uv = a[800:, :][Y0 // 2:(Y0 + H) // 2, X0:X0 + W]
            raw = np.concatenate([y.ravel(), uv.ravel()]).tobytes()
        else:
            raw = np.ascontiguousarray(a[Y0:Y0 + H, X0:X0 + W]).tobytes()
        crc = zlib.crc32(raw)
        r = fr.rec
        w.append(sp.name, FrameRecord(r.seq, r.device_ts_us, r.host_ts_us, r.recv_unix_us, 0, 0, len(raw), crc,
                                      r.exposure_us, r.iso), encode_payload(raw, sp.encoding, 1))
        expected[sp.name].append({"seq": r.seq, "device_ts_us": r.device_ts_us, "crc32": crc})
w.finalize("complete", "user", {})
(out / "expected.json").write_text(json.dumps(expected, indent=1))
