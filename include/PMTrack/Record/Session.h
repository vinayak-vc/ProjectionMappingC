/**
 * @file Session.h
 * @brief Reader and writer for capture session format v1 (`pmartgen.session/1`), the same layout as
 *        the lab tool `tools/m0_session.py` (PMArtGen docs/05_Session_Format_v1.md).
 *
 * A session is a folder with `index.json`, and per stream `<name>.bin` (frame payloads, raw or
 * per-frame zlib) plus `<name>.frames.csv` (index). Payload CRC-32 is over the uncompressed bytes.
 *
 * Thread-safety: a SessionReader/SessionWriter is used from one thread at a time (no internal
 * locking). Different objects are independent.
 */
#pragma once

#include <cstdint>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "PMTrack/Calib/Lens.h"
#include "PMTrack/Core/Result.h"

namespace pmt {

/** @brief Pixel formats of a stream (spec section 4). */
enum class PixelFormat { Gray8, Nv12, DepthU16Mm };

/** @brief Bytes of one raw frame; 0 for an invalid size. */
size_t RawFrameBytes(PixelFormat f, int32_t w, int32_t h) noexcept;
/** @brief Spec name ("GRAY8", "NV12", "DEPTH_U16_MM"). */
const char* PixelFormatName(PixelFormat f) noexcept;

/** @brief One stream descriptor from index.json. */
struct SessionStream {
    std::string name, socket;
    int32_t width = 0, height = 0;
    PixelFormat format = PixelFormat::Gray8;
    bool zlib = true; ///< Encoding "zlib" (else "raw").
    std::string dataFile, indexFile;
    size_t rawBytes() const noexcept { return RawFrameBytes(format, width, height); }
};

/** @brief One row of `<stream>.frames.csv`. */
struct FrameRecord {
    int64_t seq = 0, deviceTsUs = 0, hostTsUs = 0, recvUnixUs = 0;
    uint64_t offset = 0, storedLen = 0, rawLen = 0;
    uint32_t crc32 = 0;
    int64_t exposureUs = 0, iso = 0;
};

/** @brief CRC-32 (IEEE, zlib compatible) of a buffer. */
uint32_t Crc32(const uint8_t* data, size_t n) noexcept;

/** @brief Intrinsics of one camera socket from the session's factory calibration dump. */
struct SessionCamera {
    std::string socket;
    int32_t width = 0, height = 0;
    Lens lens;
};

/** @brief Opens a session folder and reads frames by (stream, row). */
class SessionReader {
public:
    SessionReader();
    ~SessionReader();
    SessionReader(const SessionReader&) = delete;
    SessionReader& operator=(const SessionReader&) = delete;

    /**
     * @brief Parse index.json and every frame index. Sessions that were never finalised are
     *        accepted: rows that are truncated or point past the end of the .bin are dropped.
     */
    Result Open(const std::string& dir);

    const std::string& dir() const noexcept { return dir_; }
    const std::string& status() const noexcept { return status_; }
    const std::vector<SessionStream>& streams() const noexcept { return streams_; }
    /** @brief Stream index by name or -1. */
    int FindStream(const std::string& name) const noexcept;
    /** @brief First stream with this pixel format (or -1). */
    int FindFormat(PixelFormat f) const noexcept;
    const std::vector<FrameRecord>& records(int stream) const { return records_[static_cast<size_t>(stream)]; }
    /** @brief Rows dropped while opening (truncated/out-of-range). */
    int droppedRows() const noexcept { return droppedRows_; }

    /**
     * @brief Read, inflate and verify one frame into @p raw (resized to rawLen).
     * @param[out] crcOk Optional; false on CRC mismatch (the data is still returned: the spec says to
     *             log, not abort).
     * @return failure on I/O, inflate or size errors.
     */
    Result ReadFrame(int stream, size_t row, std::vector<uint8_t>* raw, bool* crcOk);

    /** @brief Camera intrinsics (CAM_A/B/C) from index.json calibration; false if absent. */
    bool Camera(const std::string& socket, SessionCamera* out) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::string dir_, status_;
    std::vector<SessionStream> streams_;
    std::vector<std::vector<FrameRecord>> records_;
    int droppedRows_ = 0;
};

/** @brief Writes a session (same layout as the Python recorder). */
class SessionWriter {
public:
    SessionWriter();
    ~SessionWriter();
    SessionWriter(const SessionWriter&) = delete;
    SessionWriter& operator=(const SessionWriter&) = delete;

    /**
     * @brief Create the folder (must be empty or absent), open the stream files and write
     *        index.json with status "recording".
     * @param calibrationJson Optional JSON object text stored under "calibration" (empty = `{}`).
     * @param zlibLevel 1..9 (used when a stream has zlib set).
     */
    Result Open(const std::string& dir, const std::vector<SessionStream>& streams,
                const std::string& calibrationJson, int zlibLevel = 1);

    /** @brief Append one frame (raw bytes, exactly rawBytes() long) to stream @p stream. */
    Result WriteFrame(int stream, int64_t seq, int64_t deviceTsUs, int64_t hostTsUs,
                      int64_t recvUnixUs, const uint8_t* raw, size_t rawLen, int64_t exposureUs = 0,
                      int64_t iso = 0);

    /** @brief Flush and rewrite index.json atomically with status/stop_reason/stats. */
    Result Close(const std::string& status = "complete", const std::string& stopReason = "user");

    bool isOpen() const noexcept;
    int64_t framesWritten(int stream) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace pmt
