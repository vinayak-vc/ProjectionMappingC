/**
 * @file TableFrame.h
 * @brief Camera pixel <-> viewing ray <-> table-plane point conversions for one calibrated camera.
 *
 * Table frame is millimetres, +Z up; the table plane is z = 0 unless a plane height is given
 * (e.g. the top of an object). Thread-safety: immutable after Create(); all methods const.
 */
#pragma once

#include <array>

#include "PMTrack/Calib/RigProfile.h"

namespace pmt {

/** @brief 3D vector (double). */
struct Vec3 {
    double x = 0.0, y = 0.0, z = 0.0;
};

/** @brief Conversions between camera pixels and table millimetres. */
class TableFrame {
public:
    /** @brief Build from a camera that has T_cam_table; fails on a missing or non-rigid transform.
     */
    static Result Create(const CameraRig& cam, TableFrame* out);

    /** @brief Viewing ray of a pixel in table coordinates (unit direction). False if not
     * invertible. */
    bool PixelToRay(Vec2 px, Vec3* origin, Vec3* dir) const;

    /** @brief Pixel to the point on the plane z = @p planeZ (mm). False if the ray misses it. */
    bool PixelToTable(Vec2 px, double planeZ, Vec2* tableMm) const;

    /** @brief Table point (mm, at height @p z) to pixel. False if behind the camera. */
    bool TableToPixel(double x, double y, double z, Vec2* px) const;

    /** @brief Rotate a camera-frame direction into the table frame (R^T d; not normalised). */
    Vec3 CameraDirToTable(Vec3 d) const noexcept {
        return {R_[0] * d.x + R_[3] * d.y + R_[6] * d.z, R_[1] * d.x + R_[4] * d.y + R_[7] * d.z,
                R_[2] * d.x + R_[5] * d.y + R_[8] * d.z};
    }

    /** @brief True if @p px lies inside the sensor. */
    bool InImage(Vec2 px) const noexcept {
        return px.x >= 0.0 && px.y >= 0.0 && px.x <= width_ - 1 && px.y <= height_ - 1;
    }

    const Lens& lens() const noexcept { return lens_; }
    int width() const noexcept { return width_; }
    int height() const noexcept { return height_; }
    /** @brief Camera optical centre in table coordinates (mm). */
    Vec3 cameraPosition() const noexcept { return camPos_; }

private:
    Lens lens_;
    int width_ = 0, height_ = 0;
    std::array<double, 9> R_{}; ///< Table -> camera rotation (row-major).
    std::array<double, 3> t_{}; ///< Table -> camera translation.
    Vec3 camPos_;
};

} // namespace pmt
