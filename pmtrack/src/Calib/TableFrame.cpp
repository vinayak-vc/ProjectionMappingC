/**
 * @file TableFrame.cpp
 * @brief Camera pixel <-> table mm conversions (lens model + T_cam_table).
 */
#include "PMTrack/Calib/TableFrame.h"

#include <cmath>

namespace pmt {

Result TableFrame::Create(const CameraRig& cam, TableFrame* out) {
    if (!cam.hasTableTransform)
        return Result::Fail("camera " + cam.name + ": T_cam_table is missing");
    TableFrame f;
    f.lens_ = cam.lens;
    f.width_ = cam.width;
    f.height_ = cam.height;
    const Mat4& T = cam.T_cam_table;
    for (size_t r = 0; r < 3; ++r) {
        for (size_t c = 0; c < 3; ++c)
            f.R_[r * 3 + c] = T[r * 4 + c];
        f.t_[r] = T[r * 4 + 3];
    }
    // Camera centre in table coordinates: C = -R^T t.
    f.camPos_ = {-(f.R_[0] * f.t_[0] + f.R_[3] * f.t_[1] + f.R_[6] * f.t_[2]),
                 -(f.R_[1] * f.t_[0] + f.R_[4] * f.t_[1] + f.R_[7] * f.t_[2]),
                 -(f.R_[2] * f.t_[0] + f.R_[5] * f.t_[1] + f.R_[8] * f.t_[2])};
    if (out != nullptr)
        *out = f;
    return Result::Ok();
}

bool TableFrame::PixelToRay(Vec2 px, Vec3* origin, Vec3* dir) const {
    Vec2 n;
    if (!lens_.Undistort(px, &n))
        return false;
    const double len = std::sqrt(n.x * n.x + n.y * n.y + 1.0);
    const double dc[3] = {n.x / len, n.y / len, 1.0 / len};
    // Rotate camera direction into the table frame: R^T * dc.
    *dir = {R_[0] * dc[0] + R_[3] * dc[1] + R_[6] * dc[2],
            R_[1] * dc[0] + R_[4] * dc[1] + R_[7] * dc[2],
            R_[2] * dc[0] + R_[5] * dc[1] + R_[8] * dc[2]};
    *origin = camPos_;
    return true;
}

bool TableFrame::PixelToTable(Vec2 px, double planeZ, Vec2* tableMm) const {
    Vec3 o, d;
    if (!PixelToRay(px, &o, &d))
        return false;
    if (std::fabs(d.z) < 1e-9)
        return false;
    const double s = (planeZ - o.z) / d.z;
    if (s <= 0.0)
        return false;
    *tableMm = {o.x + s * d.x, o.y + s * d.y};
    return true;
}

bool TableFrame::TableToPixel(double x, double y, double z, Vec2* px) const {
    const double cx = R_[0] * x + R_[1] * y + R_[2] * z + t_[0];
    const double cy = R_[3] * x + R_[4] * y + R_[5] * z + t_[1];
    const double cz = R_[6] * x + R_[7] * y + R_[8] * z + t_[2];
    if (cz <= 1e-6)
        return false;
    *px = lens_.Project({cx / cz, cy / cz});
    return std::isfinite(px->x) && std::isfinite(px->y);
}

} // namespace pmt
