#pragma once

#include "ui/UserProfile.hpp"

#include <QImage>
#include <QString>

namespace zinc::ui::user_profile {

// Center-crops to a square, scales to kAvatarSize and masks to a circle.
[[nodiscard]] QImage avatar_image(const QImage& source);
// PNG data URL of avatar_image(source); empty for a null image.
[[nodiscard]] QString avatar_data_url(const QImage& source);

} // namespace zinc::ui::user_profile
