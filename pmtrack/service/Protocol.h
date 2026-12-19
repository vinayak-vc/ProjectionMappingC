/**
 * @file Protocol.h
 * @brief OSC protocol v1 message builders/parsers (docs/06_Interfaces_v1.md section 3), exact type tags.
 *
 *   /pm/v1/hello  s i s                       sdkVersion, protocol = 1, rigId
 *   /pm/v1/frame  h h i                       seq, deviceTimestampUs, objectCount
 *   /pm/v1/obj    i s i i i i f f f f f f     trackId, typeId, instanceId, team, class, state, x, y, theta, vx, vy, confidence
 *   /pm/v1/stats  h h f f f f i i             as pmt_stats_t
 *   /pm/v1/cmd    s                           app -> PMTrack
 * Additive (not in the frozen table): /pm/v1/health f i   driftMm (-1 = unknown), flag (1 = above 2 mm).
 * Additive: /pm/v1/status i   flag bits sent with every stats message: 1 calibration drift, 2 low depth coverage, 4 overload.
 * Additive (SKIN-01): /pm/v1/outline i i i i f f [f f ...]   trackId, version, firstPoint, totalPoints, then 1..6 points
 *   (x, y pairs, mm, local frame of the object's reported pose, counter-clockwise). An outline of n points is
 *   ceil(n / 6) such messages in one bundle (16 arguments per message at most, so every v1 client can decode it).
 */
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "Osc.h"
#include "PMTrack/C_API/Types.h"
#include "PMTrack/Pipeline/StatsCollector.h"

namespace pmt::service::proto {

constexpr const char* kHello = "/pm/v1/hello";
constexpr const char* kFrame = "/pm/v1/frame";
constexpr const char* kObj = "/pm/v1/obj";
constexpr const char* kStats = "/pm/v1/stats";
constexpr const char* kCmd = "/pm/v1/cmd";
constexpr const char* kHealth = "/pm/v1/health";
constexpr const char* kStatus = "/pm/v1/status";
constexpr const char* kOutline = "/pm/v1/outline";
constexpr int kProtocolVersion = 1;
constexpr int kOutlinePointsPerMessage = 6;
constexpr int kOutlineMaxPoints = 64;

osc::Message MakeHello(const std::string& sdkVersion, const std::string& rigId);
osc::Message MakeFrame(int64_t seq, int64_t deviceTimestampUs, int32_t objectCount);
osc::Message MakeObj(const pmt_object_t& o);
osc::Message MakeStats(const StatsReport& r);
osc::Message MakeHealth(float driftMm, bool flagged);
/** @brief Additive: /pm/v1/status i  PMT_STATS_FLAG_* bits (1 calibration drift, 2 low depth coverage, 4 overload); sent with every stats message. */
osc::Message MakeStatus(int32_t flags);

/**
 * @brief Encode one snapshot as bundles of at most @p maxSize bytes. Every bundle starts with the
 *        /pm/v1/frame message (same seq, timestamp and the TOTAL object count) followed by as many /pm/v1/obj
 *        messages as fit; more objects than fit produce further bundles that repeat the frame message and carry the
 *        next objects (a receiver completes a snapshot when it has objectCount objects for a seq). A snapshot
 *        without objects is a single frame-only bundle.
 */
std::vector<std::vector<uint8_t>> BuildSnapshotBundles(int64_t seq, int64_t deviceTimestampUs,
                                                       const pmt_object_t* objs, int32_t count,
                                                       size_t maxSize = osc::kMaxPacket);

// Parsers (strict: address and type tags must match exactly). False on mismatch.
bool ParseFrame(const osc::Message& m, int64_t* seq, int64_t* ts, int32_t* count);
bool ParseObj(const osc::Message& m, pmt_object_t* o);
bool ParseStats(const osc::Message& m, pmt_stats_t* s);
bool ParseHello(const osc::Message& m, std::string* version, int32_t* protocol, std::string* rigId);
bool ParseHealth(const osc::Message& m, float* driftMm, int32_t* flagged);
bool ParseStatus(const osc::Message& m, int32_t* flags);

/**
 * @brief Encode an outline (3..kOutlineMaxPoints points, x/y interleaved) as bundles of at most @p maxSize bytes
 *        (one bundle for any legal outline at the default size). Empty when the point count is out of range.
 */
std::vector<std::vector<uint8_t>> BuildOutlineBundles(int32_t trackId, int32_t version, const std::vector<float>& xy,
                                                      size_t maxSize = osc::kMaxPacket);
/** @brief One /pm/v1/outline part: its points are appended to @p xy (x/y interleaved). False on a malformed part. */
bool ParseOutline(const osc::Message& m, int32_t* trackId, int32_t* version, int32_t* firstPoint, int32_t* totalPoints,
                  std::vector<float>* xy);
/** @brief /pm/v1/cmd with a single string argument. */
bool ParseCmd(const osc::Message& m, std::string* cmd);
osc::Message MakeCmd(const std::string& cmd);

} // namespace pmt::service::proto
