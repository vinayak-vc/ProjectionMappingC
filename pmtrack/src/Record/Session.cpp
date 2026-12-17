/**
 * @file Session.cpp
 * @brief Session format v1 reader and writer.
 */
#include "PMTrack/Record/Session.h"

#include <zlib.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <system_error>
#include <filesystem>
#include <fstream>
#include <sstream>

#include <nlohmann/json.hpp>

#include "PMTrack/Core/Log.h"

namespace fs = std::filesystem;
using nlohmann::json;

namespace pmt {

namespace {
constexpr const char* kSchema = "pmartgen.session/1";
constexpr const char* kCsvHeader =
    "seq,device_ts_us,host_ts_us,recv_unix_us,offset,stored_len,raw_len,crc32,exposure_us,iso";

std::string U8(const fs::path& p) {
    const auto u = p.u8string();
    return std::string(u.begin(), u.end());
}

fs::path P(const std::string& s) {
    return fs::path(std::u8string(s.begin(), s.end()));
}

bool ParseFormat(const std::string& s, PixelFormat* f) {
    if (s == "GRAY8")
        *f = PixelFormat::Gray8;
    else if (s == "NV12")
        *f = PixelFormat::Nv12;
    else if (s == "DEPTH_U16_MM")
        *f = PixelFormat::DepthU16Mm;
    else
        return false;
    return true;
}

// Parses a non-negative-or-negative integer field; false on junk.
bool ParseI64(const std::string& s, int64_t* v) {
    if (s.empty())
        return false;
    char* end = nullptr;
    const long long x = std::strtoll(s.c_str(), &end, 10);
    if (end == nullptr || *end != '\0')
        return false;
    *v = x;
    return true;
}

bool ParseRow(const std::string& line, FrameRecord* r) {
    std::vector<std::string> f;
    size_t pos = 0;
    while (true) {
        const size_t c = line.find(',', pos);
        if (c == std::string::npos) {
            f.push_back(line.substr(pos));
            break;
        }
        f.push_back(line.substr(pos, c - pos));
        pos = c + 1;
    }
    if (f.size() != 10)
        return false;
    int64_t v[10];
    for (size_t i = 0; i < 10; ++i) {
        if (!ParseI64(f[i], &v[i]))
            return false;
    }
    r->seq = v[0];
    r->deviceTsUs = v[1];
    r->hostTsUs = v[2];
    r->recvUnixUs = v[3];
    r->offset = static_cast<uint64_t>(v[4]);
    r->storedLen = static_cast<uint64_t>(v[5]);
    r->rawLen = static_cast<uint64_t>(v[6]);
    r->crc32 = static_cast<uint32_t>(v[7]);
    r->exposureUs = v[8];
    r->iso = v[9];
    return true;
}
} // namespace

size_t RawFrameBytes(PixelFormat f, int32_t w, int32_t h) noexcept {
    if (w <= 0 || h <= 0)
        return 0;
    const size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
    switch (f) {
    case PixelFormat::Gray8:
        return n;
    case PixelFormat::Nv12:
        return n * 3 / 2;
    case PixelFormat::DepthU16Mm:
        return n * 2;
    }
    return 0;
}

const char* PixelFormatName(PixelFormat f) noexcept {
    switch (f) {
    case PixelFormat::Gray8:
        return "GRAY8";
    case PixelFormat::Nv12:
        return "NV12";
    case PixelFormat::DepthU16Mm:
        return "DEPTH_U16_MM";
    }
    return "?";
}

uint32_t Crc32(const uint8_t* data, size_t n) noexcept {
    uLong c = crc32(0L, Z_NULL, 0);
    // zlib takes a 32-bit length; frames are far below that, loop for safety.
    while (n > 0) {
        const uInt chunk = static_cast<uInt>(std::min<size_t>(n, 1u << 30));
        c = crc32(c, data, chunk);
        data += chunk;
        n -= chunk;
    }
    return static_cast<uint32_t>(c);
}

// ------------------------------------------------------------------ reader

struct SessionReader::Impl {
    json index;
    std::vector<std::unique_ptr<std::ifstream>> files;
    std::vector<uint8_t> stored;
};

SessionReader::SessionReader() : impl_(std::make_unique<Impl>()) {}
SessionReader::~SessionReader() = default;

int SessionReader::FindStream(const std::string& name) const noexcept {
    for (size_t i = 0; i < streams_.size(); ++i)
        if (streams_[i].name == name)
            return static_cast<int>(i);
    return -1;
}

int SessionReader::FindFormat(PixelFormat f) const noexcept {
    for (size_t i = 0; i < streams_.size(); ++i)
        if (streams_[i].format == f)
            return static_cast<int>(i);
    return -1;
}

Result SessionReader::Open(const std::string& dir) {
    streams_.clear();
    records_.clear();
    impl_->files.clear();
    droppedRows_ = 0;
    dir_ = dir;
    const fs::path root = P(dir);
    std::ifstream in(root / "index.json", std::ios::binary);
    if (!in)
        return Result::Fail(dir + ": no index.json (not a session folder)");
    try {
        impl_->index = json::parse(in);
    } catch (const std::exception& e) {
        return Result::Fail(dir + "/index.json: " + e.what());
    }
    const json& idx = impl_->index;
    if (!idx.is_object() || idx.value("schema", std::string()) != kSchema)
        return Result::Fail(dir + "/index.json: unsupported schema (expected " +
                            std::string(kSchema) + ")");
    status_ = idx.value("status", std::string());
    if (!idx.contains("streams") || !idx["streams"].is_array())
        return Result::Fail(dir + "/index.json: streams: expected an array");
    for (const json& s : idx["streams"]) {
        SessionStream st;
        try {
            st.name = s.at("name").get<std::string>();
            st.socket = s.value("socket", std::string());
            st.width = s.at("width").get<int32_t>();
            st.height = s.at("height").get<int32_t>();
            if (!ParseFormat(s.at("pixel_format").get<std::string>(), &st.format))
                return Result::Fail(dir + "/index.json: stream " + st.name +
                                    ": unknown pixel_format");
            const std::string enc = s.at("encoding").get<std::string>();
            if (enc != "raw" && enc != "zlib")
                return Result::Fail(dir + "/index.json: stream " + st.name +
                                    ": unknown encoding '" + enc + "'");
            st.zlib = enc == "zlib";
            st.dataFile = s.at("data_file").get<std::string>();
            st.indexFile = s.at("frame_index_file").get<std::string>();
        } catch (const std::exception& e) {
            return Result::Fail(dir + "/index.json: streams: " + e.what());
        }
        if (st.rawBytes() == 0)
            return Result::Fail(dir + "/index.json: stream " + st.name + ": bad size");
        streams_.push_back(std::move(st));
    }
    records_.resize(streams_.size());
    for (size_t i = 0; i < streams_.size(); ++i) {
        const SessionStream& st = streams_[i];
        std::error_code ec;
        const uintmax_t binSize = fs::file_size(root / P(st.dataFile), ec);
        if (ec)
            return Result::Fail(dir + ": cannot stat " + st.dataFile);
        std::ifstream csv(root / P(st.indexFile), std::ios::binary);
        if (!csv)
            return Result::Fail(dir + ": cannot open " + st.indexFile);
        std::string line;
        if (!std::getline(csv, line))
            return Result::Fail(dir + "/" + st.indexFile + ": empty");
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
            line.pop_back();
        if (line != kCsvHeader)
            return Result::Fail(dir + "/" + st.indexFile + ": unexpected header");
        while (std::getline(csv, line)) {
            while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
                line.pop_back();
            if (line.empty())
                continue;
            FrameRecord r;
            if (!ParseRow(line, &r) || r.offset + r.storedLen > binSize ||
                r.rawLen != st.rawBytes()) {
                ++droppedRows_; // truncated tail of an unfinalised session: stop at the first bad row
                break;
            }
            records_[i].push_back(r);
        }
    }
    impl_->files.resize(streams_.size());
    return Result::Ok();
}

Result SessionReader::ReadFrame(int stream, size_t row, std::vector<uint8_t>* raw, bool* crcOk) {
    if (stream < 0 || static_cast<size_t>(stream) >= streams_.size())
        return Result::Fail("ReadFrame: bad stream index");
    const auto& recs = records_[static_cast<size_t>(stream)];
    if (row >= recs.size())
        return Result::Fail("ReadFrame: row out of range");
    const SessionStream& st = streams_[static_cast<size_t>(stream)];
    const FrameRecord& r = recs[row];
    auto& file = impl_->files[static_cast<size_t>(stream)];
    if (!file) {
        file = std::make_unique<std::ifstream>(P(dir_) / P(st.dataFile), std::ios::binary);
        if (!*file) {
            file.reset();
            return Result::Fail(dir_ + ": cannot open " + st.dataFile);
        }
    }
    impl_->stored.resize(static_cast<size_t>(r.storedLen));
    file->clear();
    file->seekg(static_cast<std::streamoff>(r.offset));
    file->read(reinterpret_cast<char*>(impl_->stored.data()),
               static_cast<std::streamsize>(r.storedLen));
    if (!*file)
        return Result::Fail(dir_ + "/" + st.dataFile + ": short read at row " + std::to_string(row));
    raw->resize(static_cast<size_t>(r.rawLen));
    if (st.zlib) {
        uLongf outLen = static_cast<uLongf>(r.rawLen);
        const int zr = uncompress(raw->data(), &outLen, impl_->stored.data(),
                                  static_cast<uLong>(impl_->stored.size()));
        if (zr != Z_OK || outLen != r.rawLen) {
            if (crcOk != nullptr)
                *crcOk = false;
            return Result::Fail(dir_ + "/" + st.dataFile + ": inflate failed at row " +
                                std::to_string(row));
        }
    } else {
        if (r.storedLen != r.rawLen)
            return Result::Fail(dir_ + "/" + st.dataFile + ": raw frame with stored_len != raw_len");
        std::copy(impl_->stored.begin(), impl_->stored.end(), raw->begin());
    }
    if (crcOk != nullptr)
        *crcOk = Crc32(raw->data(), raw->size()) == r.crc32;
    return Result::Ok();
}

bool SessionReader::Camera(const std::string& socket, SessionCamera* out) const {
    try {
        const json& cal = impl_->index.at("calibration");
        const json& s = cal.at("sockets").at(socket);
        const json& k = s.at("camera_matrix");
        const json& d = s.at("distortion_coeffs");
        double dist[14] = {};
        const size_t nd = std::min<size_t>(d.size(), 14);
        for (size_t i = 0; i < nd; ++i)
            dist[i] = d[i].get<double>();
        out->socket = socket;
        out->width = cal.at("image_size").at(0).get<int32_t>();
        out->height = cal.at("image_size").at(1).get<int32_t>();
        out->lens = Lens(k[0][0].get<double>(), k[1][1].get<double>(), k[0][2].get<double>(),
                         k[1][2].get<double>(), nd > 5 ? LensModel::Rational14 : LensModel::Opencv5,
                         dist, static_cast<int>(nd));
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

// ------------------------------------------------------------------ writer

struct SessionWriter::Impl {
    fs::path root;
    std::vector<SessionStream> streams;
    std::vector<std::ofstream> bins, csvs;
    std::vector<uint64_t> offsets, rawTotals;
    std::vector<int64_t> counts, firstSeq, lastSeq, gaps;
    std::string calibration;
    std::string createdUtc;
    int level = 1;
    bool open = false;
    std::vector<uint8_t> comp;
    std::string error;

    /// Atomically rewrite index.json (tmp file + rename).
    Result WriteIndex(const std::string& status, const std::string& stopReason) const;
};

Result SessionWriter::Impl::WriteIndex(const std::string& status,
                                       const std::string& stopReason) const {
    json idx;
    idx["schema"] = kSchema;
    idx["session_name"] = U8(root.filename());
    idx["created_utc"] = createdUtc;
    idx["tool"] = {{"name", "PMTrack"}, {"version", "0.1.0"}};
    idx["compression"] = {{"encoding", "zlib"}, {"zlib_level", level}};
    idx["units"] = {{"depth", "mm"}, {"timestamps", "us"}};
    idx["calibration"] = json::parse(calibration);
    idx["status"] = status;
    idx["stop_reason"] = stopReason.empty() ? json(nullptr) : json(stopReason);
    if (!error.empty())
        idx["error"] = error;
    json arr = json::array();
    json stats = json::object(), perStream = json::object();
    uint64_t stored = 0;
    for (size_t i = 0; i < streams.size(); ++i) {
        const SessionStream& s = streams[i];
        arr.push_back({{"name", s.name},
                       {"socket", s.socket},
                       {"width", s.width},
                       {"height", s.height},
                       {"pixel_format", PixelFormatName(s.format)},
                       {"bytes_per_frame_raw", s.rawBytes()},
                       {"encoding", s.zlib ? "zlib" : "raw"},
                       {"data_file", s.dataFile},
                       {"frame_index_file", s.indexFile}});
        stored += offsets[i];
        perStream[s.name] = {{"frames_written", counts[i]}, {"seq_gaps", gaps[i]},
                             {"queue_drops", 0},            {"size_errors", 0},
                             {"first_seq", firstSeq[i]},    {"last_seq", lastSeq[i]},
                             {"stored_bytes", offsets[i]},  {"raw_bytes", rawTotals[i]}};
    }
    idx["streams"] = arr;
    if (status != "recording") {
        stats["stored_bytes_total"] = stored;
        stats["streams"] = perStream;
    }
    idx["stats"] = stats;
    const fs::path tmp = root / "index.json.tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out)
            return Result::Fail(U8(root) + ": cannot write index.json");
        out << idx.dump(2);
        out.flush();
        if (!out)
            return Result::Fail(U8(root) + ": write error on index.json");
    }
    std::error_code ec;
    fs::rename(tmp, root / "index.json", ec);
    if (ec) { // rename over an existing file can fail on some systems: replace explicitly
        fs::remove(root / "index.json", ec);
        fs::rename(tmp, root / "index.json", ec);
        if (ec)
            return Result::Fail(U8(root) + ": cannot replace index.json: " + ec.message());
    }
    return Result::Ok();
}

SessionWriter::SessionWriter() : impl_(std::make_unique<Impl>()) {}
SessionWriter::~SessionWriter() {
    if (impl_->open)
        (void)Close("incomplete", "write_error"); // best effort; the caller should call Close()
}

bool SessionWriter::isOpen() const noexcept {
    return impl_->open;
}

int64_t SessionWriter::framesWritten(int stream) const {
    if (stream < 0 || static_cast<size_t>(stream) >= impl_->counts.size())
        return 0;
    return impl_->counts[static_cast<size_t>(stream)];
}

Result SessionWriter::Open(const std::string& dir, const std::vector<SessionStream>& streams,
                           const std::string& calibrationJson, int zlibLevel) {
    Impl& m = *impl_;
    if (m.open)
        return Result::Fail("SessionWriter: already open");
    if (streams.empty())
        return Result::Fail("SessionWriter: no streams");
    m.root = P(dir);
    std::error_code ec;
    fs::create_directories(m.root, ec);
    if (ec)
        return Result::Fail(dir + ": cannot create folder: " + ec.message());
    if (fs::exists(m.root / "index.json"))
        return Result::Fail(dir + ": already contains a session (refusing to overwrite)");
    m.streams = streams;
    m.level = std::clamp(zlibLevel, 1, 9);
    m.calibration = calibrationJson.empty() ? "{}" : calibrationJson;
    try {
        (void)json::parse(m.calibration);
    } catch (const std::exception& e) {
        return Result::Fail(std::string("SessionWriter: calibration is not valid JSON: ") + e.what());
    }
    const size_t n = streams.size();
    m.bins.clear();
    m.csvs.clear();
    m.bins.resize(n);
    m.csvs.resize(n);
    m.offsets.assign(n, 0);
    m.rawTotals.assign(n, 0);
    m.counts.assign(n, 0);
    m.firstSeq.assign(n, 0);
    m.lastSeq.assign(n, 0);
    m.gaps.assign(n, 0);
    for (size_t i = 0; i < n; ++i) {
        SessionStream& s = m.streams[i];
        if (s.rawBytes() == 0 || s.name.empty())
            return Result::Fail("SessionWriter: stream " + std::to_string(i) + " is invalid");
        s.dataFile = s.name + ".bin";
        s.indexFile = s.name + ".frames.csv";
        m.bins[i].open(m.root / P(s.dataFile), std::ios::binary | std::ios::trunc);
        m.csvs[i].open(m.root / P(s.indexFile), std::ios::binary | std::ios::trunc);
        if (!m.bins[i] || !m.csvs[i])
            return Result::Fail(dir + ": cannot create stream files for " + s.name);
        m.csvs[i] << kCsvHeader << "\n";
    }
    char buf[64];
    const std::time_t t = std::time(nullptr);
    std::tm tmv{};
#ifdef _WIN32
    gmtime_s(&tmv, &t);
#else
    gmtime_r(&t, &tmv);
#endif
    std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%S+00:00", &tmv);
    m.createdUtc = buf;
    m.open = true;
    // Write the "recording" index now so a crash leaves a readable session.
    return m.WriteIndex("recording", "");
}

Result SessionWriter::WriteFrame(int stream, int64_t seq, int64_t deviceTsUs, int64_t hostTsUs,
                                 int64_t recvUnixUs, const uint8_t* raw, size_t rawLen,
                                 int64_t exposureUs, int64_t iso) {
    Impl& m = *impl_;
    if (!m.open)
        return Result::Fail("SessionWriter: not open");
    if (stream < 0 || static_cast<size_t>(stream) >= m.streams.size())
        return Result::Fail("SessionWriter: bad stream index");
    const size_t i = static_cast<size_t>(stream);
    const SessionStream& s = m.streams[i];
    if (rawLen != s.rawBytes() || raw == nullptr)
        return Result::Fail("SessionWriter: frame size mismatch for stream " + s.name);
    const uint8_t* payload = raw;
    size_t stored = rawLen;
    if (s.zlib) {
        uLongf bound = compressBound(static_cast<uLong>(rawLen));
        m.comp.resize(bound);
        if (compress2(m.comp.data(), &bound, raw, static_cast<uLong>(rawLen), m.level) != Z_OK)
            return Result::Fail("SessionWriter: zlib failed");
        payload = m.comp.data();
        stored = bound;
    }
    const uint32_t crc = Crc32(raw, rawLen);
    m.bins[i].write(reinterpret_cast<const char*>(payload), static_cast<std::streamsize>(stored));
    m.csvs[i] << seq << ',' << deviceTsUs << ',' << hostTsUs << ',' << recvUnixUs << ','
              << m.offsets[i] << ',' << stored << ',' << rawLen << ',' << crc << ',' << exposureUs
              << ',' << iso << "\n";
    if (!m.bins[i] || !m.csvs[i]) {
        m.error = "write error on stream " + s.name;
        return Result::Fail("SessionWriter: " + m.error);
    }
    if (m.counts[i] == 0)
        m.firstSeq[i] = seq;
    else if (seq > m.lastSeq[i] + 1)
        m.gaps[i] += seq - m.lastSeq[i] - 1;
    m.lastSeq[i] = seq;
    m.offsets[i] += stored;
    m.rawTotals[i] += rawLen;
    ++m.counts[i];
    return Result::Ok();
}

Result SessionWriter::Close(const std::string& status, const std::string& stopReason) {
    Impl& m = *impl_;
    if (!m.open)
        return Result::Ok();
    for (size_t i = 0; i < m.bins.size(); ++i) {
        m.bins[i].flush();
        m.csvs[i].flush();
        m.bins[i].close();
        m.csvs[i].close();
    }
    m.open = false;
    return m.WriteIndex(status, stopReason);
}

} // namespace pmt
